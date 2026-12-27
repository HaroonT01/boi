#include "friends.hpp"

#include "../demonware/services/bd_storage.hpp"
#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "command.hpp"
#include "network.hpp"
#include "party.hpp"
#include "steam.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace friends {
namespace {
std::mutex friends_mutex;
std::vector<friend_entry> entries;

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string sanitize_field(const std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char c : sv) {
    if (c == '|' || c == '\\' || c == '\r' || c == '\n') {
      continue;
    }
    out.push_back(c);
  }
  while (!out.empty() && std::isspace(static_cast<unsigned char>(out.front()))) {
    out.erase(out.begin());
  }
  while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) {
    out.pop_back();
  }
  return out;
}

uint64_t derive_xuid(const std::string_view name, const std::string_view address) {
  uint64_t hash = 14695981039346656037ULL;
  auto mix = [&](const std::string_view s) {
    for (const unsigned char c : s) {
      hash ^= static_cast<uint64_t>(std::tolower(c));
      hash *= 1099511628211ULL;
    }
  };
  mix(name);
  mix("@");
  mix(address);
  uint32_t low = static_cast<uint32_t>(hash ^ (hash >> 32));
  if (low == 0) {
    low = 1;
  }
  return 0x0110000100000000ULL | static_cast<uint64_t>(low);
}

std::filesystem::path friends_file_path() { return demonware::storage_root() / "friends.txt"; }

void save_locked() {
  const auto path = friends_file_path();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  for (const auto &e : entries) {
    char xuid_buf[32];
    std::snprintf(xuid_buf, sizeof(xuid_buf), "%llx", static_cast<unsigned long long>(e.xuid));
    out << xuid_buf << '|' << e.name << '|' << e.address_str << '\n';
  }
}

presence_state parse_state(const std::string_view s) {
  const std::string low = to_lower(s);
  if (low == "in_game" || low == "3") {
    return presence_state::in_game;
  }
  if (low == "in_lobby" || low == "2") {
    return presence_state::in_lobby;
  }
  if (low == "online" || low == "1") {
    return presence_state::online;
  }
  return presence_state::offline;
}

presence_state local_presence_state(std::string &out_server, std::string &out_status) {
  const auto p = party::snapshot();
  if (p.current_state == party::state::in_match || p.current_state == party::state::launching) {
    out_server = p.target_server;
    out_status = "in party match";
    return presence_state::in_game;
  }
  if (p.current_state == party::state::in_lobby) {
    out_server.clear();
    out_status = "in party lobby (" + std::to_string(p.members.size()) + ")";
    return presence_state::in_lobby;
  }
  const std::string last = network::last_target();
  if (!last.empty()) {
    out_server = last;
    out_status = "connected";
    return presence_state::in_game;
  }
  out_server.clear();
  out_status = "menus";
  return presence_state::online;
}

void update_friend_from_presence_locked(const engine::netadr_t &from, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const std::string from_str = network::format_address(from);
  uint64_t sender_xuid = 0;
  if (const auto it = fields.find("xuid"); it != fields.end() && !it->second.empty()) {
    sender_xuid = std::strtoull(it->second.c_str(), nullptr, 16);
  }

  for (auto &e : entries) {
    const bool match_addr = (e.address_str == from_str);
    const bool match_xuid = (sender_xuid != 0 && e.xuid == sender_xuid);
    if (!match_addr && !match_xuid) {
      continue;
    }
    if (const auto it = fields.find("name"); it != fields.end() && !it->second.empty()) {
      e.name = sanitize_field(it->second);
    }
    if (sender_xuid != 0) {
      e.xuid = sender_xuid;
    }
    e.address = from;
    e.address_str = from_str;
    if (const auto it = fields.find("state"); it != fields.end()) {
      e.state = parse_state(it->second);
    } else {
      e.state = presence_state::online;
    }
    if (const auto it = fields.find("server"); it != fields.end()) {
      e.current_server = it->second;
    } else {
      e.current_server.clear();
    }
    if (const auto it = fields.find("status"); it != fields.end()) {
      e.status_text = it->second;
    }
    e.last_seen = std::chrono::steady_clock::now();
    return;
  }
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    reload();

    network::on("friendPing", [](const engine::netadr_t &from, const command::params &args) {
      handle_presence_ping(from, args.join(1));
      return true;
    });

    network::on("friendPong", [](const engine::netadr_t &from, const command::params &args) {
      handle_presence_pong(from, args.join(1));
      return true;
    });

    command::add("friends_add", [](const command::params &args) {
      if (args.size() < 3) {
        logging::write("[friends] usage: friends_add <name> <ip[:port]> [xuid_hex]");
        return;
      }
      uint64_t xuid = 0;
      if (args.size() >= 4) {
        xuid = std::strtoull(args.get(3), nullptr, 16);
      }
      if (add(args.get(1), args.get(2), xuid)) {
        logging::write("[friends] added friend %s (%s)", args.get(1), args.get(2));
      } else {
        logging::write("[friends] failed to add friend (invalid name or address)");
      }
    });

    command::add("friends_remove", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[friends] usage: friends_remove <name|ip[:port]>");
        return;
      }
      if (remove(args.get(1))) {
        logging::write("[friends] removed %s", args.get(1));
      } else {
        logging::write("[friends] not found: %s", args.get(1));
      }
    });

    command::add("friends_list", [] {
      const auto all = list();
      logging::write("[friends] #  Name                 State     Address               Server / Status");
      for (size_t i = 0; i < all.size(); ++i) {
        const auto &f = all[i];
        const std::string extra = !f.current_server.empty() ? f.current_server : f.status_text;
        logging::write("[friends] %-2zu %-20s %-9s %-21s %s", i + 1, f.name.c_str(), state_name(f.state),
                       f.address_str.c_str(), extra.empty() ? "-" : extra.c_str());
      }
      logging::write("[friends] %zu friend(s)", all.size());
    });

    command::add("friends_refresh", [] { refresh_presence(); });

    command::add("friends_join", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[friends] usage: friends_join <name|index>");
        return;
      }
      if (!join(args.get(1))) {
        logging::write("[friends] unable to join friend: %s", args.get(1));
      }
    });
  }
};
} // namespace

const char *state_name(const presence_state state) {
  switch (state) {
  case presence_state::online:
    return "online";
  case presence_state::in_lobby:
    return "in_lobby";
  case presence_state::in_game:
    return "in_game";
  case presence_state::offline:
  default:
    return "offline";
  }
}

void clear() {
  std::lock_guard lock(friends_mutex);
  entries.clear();
}

void reload() {
  std::vector<friend_entry> loaded;
  std::ifstream in(friends_file_path());
  std::string line;
  while (std::getline(in, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
      line.pop_back();
    }
    if (line.empty() || line.front() == '#') {
      continue;
    }
    const size_t p1 = line.find('|');
    const size_t p2 = (p1 == std::string::npos) ? std::string::npos : line.find('|', p1 + 1);
    if (p1 == std::string::npos || p2 == std::string::npos) {
      continue;
    }
    const std::string xuid_s = line.substr(0, p1);
    const std::string name = sanitize_field(line.substr(p1 + 1, p2 - p1 - 1));
    const std::string addr_s = sanitize_field(line.substr(p2 + 1));
    engine::netadr_t adr{};
    if (name.empty() || !network::parse_address(addr_s, adr)) {
      continue;
    }
    friend_entry e;
    e.address = adr;
    e.address_str = network::format_address(adr);
    e.name = name;
    e.xuid = std::strtoull(xuid_s.c_str(), nullptr, 16);
    if (e.xuid == 0) {
      e.xuid = derive_xuid(e.name, e.address_str);
    }
    loaded.push_back(std::move(e));
  }
  std::lock_guard lock(friends_mutex);
  entries = std::move(loaded);
}

bool add(const std::string_view name, const std::string_view address, const uint64_t xuid) {
  const std::string clean_name = sanitize_field(name);
  if (clean_name.empty()) {
    return false;
  }
  engine::netadr_t adr{};
  if (!network::parse_address(address, adr)) {
    return false;
  }
  const std::string formatted = network::format_address(adr);
  const uint64_t resolved_xuid = xuid != 0 ? xuid : derive_xuid(clean_name, formatted);

  std::lock_guard lock(friends_mutex);
  const std::string low_name = to_lower(clean_name);
  for (auto &e : entries) {
    if (to_lower(e.name) == low_name || e.address_str == formatted || e.xuid == resolved_xuid) {
      e.name = clean_name;
      e.address = adr;
      e.address_str = formatted;
      e.xuid = resolved_xuid;
      save_locked();
      return true;
    }
  }

  friend_entry entry;
  entry.xuid = resolved_xuid;
  entry.name = clean_name;
  entry.address = adr;
  entry.address_str = formatted;
  entries.push_back(std::move(entry));
  save_locked();
  return true;
}

bool remove(const std::string_view name_or_address) {
  const std::string low = to_lower(name_or_address);
  engine::netadr_t parsed{};
  const std::string formatted = network::parse_address(name_or_address, parsed) ? network::format_address(parsed) : "";

  std::lock_guard lock(friends_mutex);
  const size_t before = entries.size();
  entries.erase(std::remove_if(entries.begin(), entries.end(),
                               [&](const friend_entry &e) {
                                 return to_lower(e.name) == low || (!formatted.empty() && e.address_str == formatted) ||
                                        e.address_str == name_or_address;
                               }),
                entries.end());
  if (entries.size() != before) {
    save_locked();
    return true;
  }
  return false;
}

std::vector<friend_entry> list() {
  std::lock_guard lock(friends_mutex);
  return entries;
}

size_t count() {
  std::lock_guard lock(friends_mutex);
  return entries.size();
}

bool get_by_index(const size_t zero_based_index, friend_entry &out) {
  std::lock_guard lock(friends_mutex);
  if (zero_based_index >= entries.size()) {
    return false;
  }
  out = entries[zero_based_index];
  return true;
}

bool find(const std::string_view name_or_address, friend_entry &out) {
  const std::string low = to_lower(name_or_address);
  engine::netadr_t parsed{};
  const std::string formatted = network::parse_address(name_or_address, parsed) ? network::format_address(parsed) : "";

  std::lock_guard lock(friends_mutex);
  for (const auto &e : entries) {
    if (to_lower(e.name) == low || (!formatted.empty() && e.address_str == formatted) ||
        e.address_str == name_or_address) {
      out = e;
      return true;
    }
  }
  return false;
}

bool find_by_xuid(const uint64_t xuid, friend_entry &out) {
  if (xuid == 0) {
    return false;
  }
  std::lock_guard lock(friends_mutex);
  for (const auto &e : entries) {
    if (e.xuid == xuid) {
      out = e;
      return true;
    }
  }
  return false;
}

std::string build_presence_info(const presence_state state, const std::string_view current_server,
                                const std::string_view status_text) {
  char xuid_buf[32];
  std::snprintf(xuid_buf, sizeof(xuid_buf), "%llx", static_cast<unsigned long long>(steam::user_id()));
  const char *mode = game::identify().which == game::mode::singleplayer ? "sp" : "mp";
  std::string out = "\\xuid\\";
  out += xuid_buf;
  out += "\\name\\";
  out += sanitize_field(steam::player_name());
  out += "\\state\\";
  out += state_name(state);
  out += "\\mode\\";
  out += mode;
  if (!current_server.empty()) {
    out += "\\server\\";
    out += sanitize_field(current_server);
  }
  if (!status_text.empty()) {
    out += "\\status\\";
    out += sanitize_field(status_text);
  }
  return out;
}

void refresh_presence() {
  std::string server;
  std::string status;
  const presence_state st = local_presence_state(server, status);
  const std::string payload = build_presence_info(st, server, status);

  const auto snapshot_list = list();
  if (loader::unpacked()) {
    for (const auto &f : snapshot_list) {
      network::send(f.address, "friendPing", payload);
    }
  }
  logging::write("[friends] pinged %zu friend(s)", snapshot_list.size());
}

void handle_presence_ping(const engine::netadr_t &from, const std::string_view info_string) {
  {
    std::lock_guard lock(friends_mutex);
    update_friend_from_presence_locked(from, info_string);
  }
  if (loader::unpacked()) {
    std::string server;
    std::string status;
    const presence_state st = local_presence_state(server, status);
    network::send(from, "friendPong", build_presence_info(st, server, status));
  }
}

void handle_presence_pong(const engine::netadr_t &from, const std::string_view info_string) {
  std::lock_guard lock(friends_mutex);
  update_friend_from_presence_locked(from, info_string);
}

bool join(const std::string_view name_or_index) {
  friend_entry target{};
  bool found = false;

  bool all_digits = !name_or_index.empty();
  for (const char c : name_or_index) {
    if (c < '0' || c > '9') {
      all_digits = false;
      break;
    }
  }
  if (all_digits) {
    const int idx = std::atoi(std::string(name_or_index).c_str());
    if (idx > 0) {
      found = get_by_index(static_cast<size_t>(idx - 1), target);
    }
  }
  if (!found) {
    found = find(name_or_index, target);
  }
  if (!found) {
    return false;
  }

  if (target.state == presence_state::in_game && !target.current_server.empty()) {
    logging::write("[friends] joining %s's server (%s)", target.name.c_str(), target.current_server.c_str());
    return network::connect_to(target.current_server);
  }
  if (target.state == presence_state::in_lobby) {
    logging::write("[friends] joining %s's party lobby (%s)", target.name.c_str(), target.address_str.c_str());
    return party::join(target.address_str);
  }
  logging::write("[friends] joining %s directly at %s", target.name.c_str(), target.address_str.c_str());
  return network::connect_to(target.address_str);
}

REGISTER_COMPONENT(component)
} // namespace friends
