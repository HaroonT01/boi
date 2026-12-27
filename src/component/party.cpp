#include "party.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "command.hpp"
#include "friends.hpp"
#include "network.hpp"
#include "scheduler.hpp"
#include "steam.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace party {
namespace {
std::mutex party_mutex;
info active_party{};
engine::netadr_t leader_address{};
bool has_leader_address = false;
invite_info latest_invite{};
bool invite_pending = false;
std::atomic<uint64_t> party_id_seq{1};

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string sanitize(const std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char c : sv) {
    if (c == '\\' || c == ';' || c == ',' || c == '\r' || c == '\n') {
      continue;
    }
    out.push_back(c);
  }
  return out;
}

std::string hex_u64(const uint64_t v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(v));
  return buf;
}

uint64_t parse_hex_u64(const std::string &s) { return s.empty() ? 0ULL : std::strtoull(s.c_str(), nullptr, 16); }

state parse_state(const std::string_view sv) {
  const std::string low = to_lower(sv);
  if (low == "in_lobby" || low == "lobby") {
    return state::in_lobby;
  }
  if (low == "launching") {
    return state::launching;
  }
  if (low == "in_match" || low == "match") {
    return state::in_match;
  }
  return state::idle;
}

size_t default_max_members() { return game::identify().which == game::mode::singleplayer ? 4 : 6; }

bool is_local_leader_locked() {
  return active_party.current_state != state::idle && active_party.leader_xuid == steam::user_id();
}

std::string serialize_state_locked() {
  std::string out = "\\party\\" + hex_u64(active_party.party_id);
  out += "\\state\\";
  out += state_name(active_party.current_state);
  out += "\\leader\\" + hex_u64(active_party.leader_xuid);
  if (!active_party.target_server.empty()) {
    out += "\\server\\" + sanitize(active_party.target_server);
  }
  std::string members_blob;
  for (size_t i = 0; i < active_party.members.size(); ++i) {
    if (i > 0) {
      members_blob.push_back(';');
    }
    const auto &m = active_party.members[i];
    members_blob += hex_u64(m.xuid);
    members_blob.push_back(',');
    members_blob += sanitize(m.name);
    members_blob.push_back(',');
    members_blob += sanitize(m.address_str);
    members_blob.push_back(',');
    members_blob.push_back(m.ready ? '1' : '0');
  }
  out += "\\members\\" + members_blob;
  return out;
}

void collect_remote_targets_locked(std::vector<engine::netadr_t> &targets) {
  targets.clear();
  for (const auto &m : active_party.members) {
    if (!m.is_local && (m.address.type == engine::netadr_type::ip || m.address.type == engine::netadr_type::loopback)) {
      targets.push_back(m.address);
    }
  }
}

void send_to_targets(const std::vector<engine::netadr_t> &targets, const std::string_view cmd,
                     const std::string_view payload) {
  if (!loader::unpacked()) {
    return;
  }
  for (const auto &adr : targets) {
    network::send(adr, cmd, payload);
  }
}

void broadcast_state_if_leader() {
  std::vector<engine::netadr_t> targets;
  std::string payload;
  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return;
    }
    collect_remote_targets_locked(targets);
    payload = serialize_state_locked();
  }
  send_to_targets(targets, "partyState", payload);
}

bool all_ready_locked() {
  if (active_party.current_state == state::idle || active_party.members.empty()) {
    return false;
  }
  return std::all_of(active_party.members.begin(), active_party.members.end(),
                     [](const member &m) { return m.ready; });
}

void parse_members_blob(const std::string_view blob, const uint64_t leader_xuid, const engine::netadr_t &from,
                        std::vector<member> &out) {
  out.clear();
  size_t pos = 0;
  const uint64_t self_xuid = steam::user_id();
  const auto now = std::chrono::steady_clock::now();
  while (pos < blob.size()) {
    const size_t next = blob.find(';', pos);
    const std::string_view item = (next == std::string_view::npos) ? blob.substr(pos) : blob.substr(pos, next - pos);
    if (!item.empty()) {
      const size_t c1 = item.find(',');
      const size_t c2 = (c1 == std::string_view::npos) ? std::string_view::npos : item.find(',', c1 + 1);
      const size_t c3 = (c2 == std::string_view::npos) ? std::string_view::npos : item.find(',', c2 + 1);
      if (c1 != std::string_view::npos && c2 != std::string_view::npos && c3 != std::string_view::npos) {
        member m{};
        m.xuid = parse_hex_u64(std::string(item.substr(0, c1)));
        m.name = std::string(item.substr(c1 + 1, c2 - c1 - 1));
        const std::string addr_str(item.substr(c2 + 1, c3 - c2 - 1));
        if (!addr_str.empty() && network::parse_address(addr_str, m.address)) {
          m.address_str = network::format_address(m.address);
        } else if (m.xuid == leader_xuid) {
          m.address = from;
          m.address_str = network::format_address(from);
        }
        const std::string_view rdy = item.substr(c3 + 1);
        m.ready = (!rdy.empty() && rdy[0] == '1');
        m.is_leader = (m.xuid == leader_xuid);
        m.is_local = (m.xuid == self_xuid);
        m.last_seen = now;
        out.push_back(std::move(m));
      }
    }
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    network::on("partyInvite", [](const engine::netadr_t &from, const command::params &args) {
      return handle_invite(from, args.join(1));
    });
    network::on("partyJoin", [](const engine::netadr_t &from, const command::params &args) {
      return handle_join(from, args.join(1));
    });
    network::on("partyLeave", [](const engine::netadr_t &from, const command::params &args) {
      return handle_leave(from, args.join(1));
    });
    network::on("partyReady", [](const engine::netadr_t &from, const command::params &args) {
      return handle_ready(from, args.join(1));
    });
    network::on("partyState", [](const engine::netadr_t &from, const command::params &args) {
      return handle_state(from, args.join(1));
    });
    network::on("partyFollow", [](const engine::netadr_t &from, const command::params &args) {
      return handle_follow(from, args.join(1));
    });
    network::on("partyReturn", [](const engine::netadr_t &from, const command::params &args) {
      return handle_return(from, args.join(1));
    });

    // Periodic leader state heartbeat (every 10 seconds) so followers stay synchronized.
    scheduler::loop([] { broadcast_state_if_leader(); }, scheduler::pipeline::async, std::chrono::seconds(10));

    command::add("party_create", [] {
      const uint64_t id = create();
      logging::write("[party] created party %s (leader=%s)", hex_u64(id).c_str(), steam::player_name());
    });

    command::add("party_invite", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[party] usage: party_invite <friend_name|ip[:port]>");
        return;
      }
      if (!invite(args.get(1))) {
        logging::write("[party] failed to invite %s (create a party as leader first, or check address)", args.get(1));
      }
    });

    command::add("party_accept", [] {
      if (!accept_invite()) {
        logging::write("[party] no pending invite");
      }
    });

    command::add("party_decline", [] {
      if (!has_pending_invite()) {
        logging::write("[party] no pending invite");
        return;
      }
      decline_invite();
      logging::write("[party] declined invite");
    });

    command::add("party_join", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[party] usage: party_join <ip[:port]>");
        return;
      }
      if (!join(args.get(1))) {
        logging::write("[party] invalid party leader address: %s", args.get(1));
      }
    });

    command::add("party_leave", [] {
      if (!leave()) {
        logging::write("[party] not currently in a party");
      }
    });

    command::add("party_ready", [](const command::params &args) {
      bool ok = false;
      if (args.size() >= 2) {
        const bool val = std::atoi(args.get(1)) != 0 || to_lower(args.get(1)) == "true";
        ok = set_ready(val);
      } else {
        ok = toggle_ready();
      }
      if (!ok) {
        logging::write("[party] join or create a party before readying up");
      }
    });

    command::add("party_launch", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[party] usage: party_launch <ip[:port]> [force]");
        return;
      }
      const bool force = args.size() >= 3 && to_lower(args.get(2)) == "force";
      if (!launch(args.get(1), force)) {
        logging::write("[party] launch refused (must be party leader, valid address, and all members ready or 'force')");
      }
    });

    command::add("party_return", [] {
      if (!return_to_lobby()) {
        logging::write("[party] not currently in a party");
      }
    });

    command::add("party_kick", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[party] usage: party_kick <name|xuid>");
        return;
      }
      if (!kick(args.get(1))) {
        logging::write("[party] unable to kick %s", args.get(1));
      }
    });

    command::add("party_status", [] {
      const auto p = snapshot();
      if (p.current_state == state::idle) {
        logging::write("[party] not in a party");
        return;
      }
      logging::write("[party] id=%s state=%s members=%zu/%zu all_ready=%s server=%s", hex_u64(p.party_id).c_str(),
                     state_name(p.current_state), p.members.size(), p.max_members, all_ready() ? "yes" : "no",
                     p.target_server.empty() ? "(lobby)" : p.target_server.c_str());
      for (const auto &m : p.members) {
        logging::write("[party]   %s%s [%s] (%s)", m.name.c_str(), m.is_leader ? " *leader*" : "",
                       m.ready ? "READY" : "not ready", m.address_str.empty() ? "local" : m.address_str.c_str());
      }
    });
  }
};
} // namespace

const char *state_name(const state s) {
  switch (s) {
  case state::in_lobby:
    return "in_lobby";
  case state::launching:
    return "launching";
  case state::in_match:
    return "in_match";
  case state::idle:
  default:
    return "idle";
  }
}

void reset() {
  std::lock_guard lock(party_mutex);
  active_party = info{};
  active_party.max_members = default_max_members();
  leader_address = engine::netadr_t{};
  has_leader_address = false;
  latest_invite = invite_info{};
  invite_pending = false;
}

uint64_t create() {
  std::lock_guard lock(party_mutex);
  active_party = info{};
  active_party.party_id =
      (static_cast<uint64_t>(steam::user_id() & 0xFFFFFFFFULL) << 16) ^ party_id_seq.fetch_add(1, std::memory_order_relaxed);
  if (active_party.party_id == 0) {
    active_party.party_id = 1;
  }
  active_party.current_state = state::in_lobby;
  active_party.leader_xuid = steam::user_id();
  active_party.auto_follow = true;
  active_party.max_members = default_max_members();

  member self{};
  self.xuid = steam::user_id();
  self.name = sanitize(steam::player_name());
  self.is_leader = true;
  self.ready = false;
  self.is_local = true;
  self.last_seen = std::chrono::steady_clock::now();
  active_party.members.push_back(std::move(self));

  leader_address = engine::netadr_t{};
  has_leader_address = false;
  return active_party.party_id;
}

bool invite(const std::string_view friend_or_address) {
  engine::netadr_t target{};
  friends::friend_entry fe{};
  if (friends::find(friend_or_address, fe)) {
    target = fe.address;
  } else if (!network::parse_address(friend_or_address, target)) {
    return false;
  }

  std::string payload;
  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return false;
    }
    const char *mode = game::identify().which == game::mode::singleplayer ? "sp" : "mp";
    payload = "\\party\\" + hex_u64(active_party.party_id) + "\\leader\\" + sanitize(steam::player_name()) +
              "\\leader_xuid\\" + hex_u64(steam::user_id()) + "\\mode\\" + mode;
  }
  if (loader::unpacked()) {
    network::send(target, "partyInvite", payload);
  }
  logging::write("[party] sent party invite to %s", network::format_address(target).c_str());
  return true;
}

bool has_pending_invite() {
  std::lock_guard lock(party_mutex);
  return invite_pending;
}

bool pending_invite(invite_info &out) {
  std::lock_guard lock(party_mutex);
  if (!invite_pending) {
    return false;
  }
  out = latest_invite;
  return true;
}

bool accept_invite() {
  invite_info inv{};
  {
    std::lock_guard lock(party_mutex);
    if (!invite_pending) {
      return false;
    }
    inv = latest_invite;
    invite_pending = false;
  }
  return join(inv.leader_address_str, inv.party_id);
}

void decline_invite() {
  std::lock_guard lock(party_mutex);
  invite_pending = false;
  latest_invite = invite_info{};
}

bool join(const std::string_view leader_addr_str, const uint64_t party_id) {
  engine::netadr_t adr{};
  friends::friend_entry fe{};
  if (friends::find(leader_addr_str, fe)) {
    adr = fe.address;
  } else if (!network::parse_address(leader_addr_str, adr)) {
    return false;
  }

  std::string payload;
  {
    std::lock_guard lock(party_mutex);
    active_party = info{};
    active_party.party_id = party_id;
    active_party.current_state = state::in_lobby;
    active_party.leader_xuid = 0;
    active_party.auto_follow = true;
    active_party.max_members = default_max_members();

    member self{};
    self.xuid = steam::user_id();
    self.name = sanitize(steam::player_name());
    self.is_leader = false;
    self.ready = false;
    self.is_local = true;
    self.last_seen = std::chrono::steady_clock::now();
    active_party.members.push_back(std::move(self));

    leader_address = adr;
    has_leader_address = true;

    payload = "\\party\\" + hex_u64(party_id) + "\\xuid\\" + hex_u64(steam::user_id()) + "\\name\\" +
              sanitize(steam::player_name());
  }

  if (loader::unpacked()) {
    network::send(adr, "partyJoin", payload);
  }
  logging::write("[party] requested to join party at %s", network::format_address(adr).c_str());
  return true;
}

bool leave() {
  std::vector<engine::netadr_t> targets;
  std::string payload;
  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle) {
      return false;
    }
    payload = "\\party\\" + hex_u64(active_party.party_id) + "\\xuid\\" + hex_u64(steam::user_id());
    if (is_local_leader_locked()) {
      collect_remote_targets_locked(targets);
    } else if (has_leader_address) {
      targets.push_back(leader_address);
    }
    active_party = info{};
    active_party.max_members = default_max_members();
    leader_address = engine::netadr_t{};
    has_leader_address = false;
  }
  send_to_targets(targets, "partyLeave", payload);
  logging::write("[party] left party");
  return true;
}

bool kick(const std::string_view name_or_xuid) {
  engine::netadr_t kicked_adr{};
  bool had_adr = false;
  std::string kick_payload;
  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return false;
    }
    const std::string low = to_lower(name_or_xuid);
    const uint64_t target_xuid = parse_hex_u64(std::string(name_or_xuid));
    auto it = std::find_if(active_party.members.begin(), active_party.members.end(), [&](const member &m) {
      if (m.is_local) {
        return false;
      }
      return to_lower(m.name) == low || (target_xuid != 0 && m.xuid == target_xuid);
    });
    if (it == active_party.members.end()) {
      return false;
    }
    kicked_adr = it->address;
    had_adr = (kicked_adr.type == engine::netadr_type::ip || kicked_adr.type == engine::netadr_type::loopback);
    kick_payload = "\\party\\" + hex_u64(active_party.party_id) + "\\xuid\\" + hex_u64(it->xuid) + "\\kicked\\1";
    logging::write("[party] kicked %s from party", it->name.c_str());
    active_party.members.erase(it);
  }
  if (had_adr && loader::unpacked()) {
    network::send(kicked_adr, "partyLeave", kick_payload);
  }
  broadcast_state_if_leader();
  return true;
}

bool set_ready(const bool ready) {
  bool leader_now = false;
  bool everyone_ready = false;
  engine::netadr_t leader_adr{};
  bool send_to_leader = false;
  std::string payload;

  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle) {
      return false;
    }
    for (auto &m : active_party.members) {
      if (m.is_local) {
        m.ready = ready;
      }
    }
    leader_now = is_local_leader_locked();
    everyone_ready = all_ready_locked();
    if (!leader_now && has_leader_address) {
      leader_adr = leader_address;
      send_to_leader = true;
      payload = "\\party\\" + hex_u64(active_party.party_id) + "\\xuid\\" + hex_u64(steam::user_id()) + "\\ready\\" +
                (ready ? "1" : "0");
    }
  }

  logging::write("[party] local player is now %s", ready ? "READY" : "not ready");
  if (leader_now) {
    broadcast_state_if_leader();
    if (everyone_ready) {
      logging::write("[party] all party members are READY");
    }
  } else if (send_to_leader && loader::unpacked()) {
    network::send(leader_adr, "partyReady", payload);
  }
  return true;
}

bool toggle_ready() {
  bool current = false;
  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle) {
      return false;
    }
    for (const auto &m : active_party.members) {
      if (m.is_local) {
        current = m.ready;
        break;
      }
    }
  }
  return set_ready(!current);
}

bool all_ready() {
  std::lock_guard lock(party_mutex);
  return all_ready_locked();
}

bool launch(const std::string_view server_address, const bool force) {
  engine::netadr_t adr{};
  if (!network::parse_address(server_address, adr)) {
    return false;
  }
  const std::string formatted = network::format_address(adr);

  std::vector<engine::netadr_t> targets;
  std::string follow_payload;
  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return false;
    }
    if (!force && !all_ready_locked()) {
      logging::write("[party] cannot launch yet: waiting for all members to ready up");
      return false;
    }
    active_party.current_state = state::in_match;
    active_party.target_server = formatted;
    collect_remote_targets_locked(targets);
    follow_payload = "\\party\\" + hex_u64(active_party.party_id) + "\\server\\" + formatted;
  }

  logging::write("[party] launching party (%zu follower(s)) to %s", targets.size(), formatted.c_str());
  send_to_targets(targets, "partyFollow", follow_payload);
  broadcast_state_if_leader();
  return network::connect_to(formatted);
}

void on_local_connect(const std::string_view server_address) {
  std::vector<engine::netadr_t> targets;
  std::string follow_payload;
  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return;
    }
    if (active_party.current_state == state::in_match && active_party.target_server == server_address) {
      return; // Already broadcasted by party::launch()
    }
    active_party.current_state = state::in_match;
    active_party.target_server = std::string(server_address);
    collect_remote_targets_locked(targets);
    follow_payload = "\\party\\" + hex_u64(active_party.party_id) + "\\server\\" + active_party.target_server;
  }
  if (!targets.empty()) {
    logging::write("[party] leader connected to %.*s; notifying %zu follower(s)", static_cast<int>(server_address.size()),
                   server_address.data(), targets.size());
    send_to_targets(targets, "partyFollow", follow_payload);
  }
  broadcast_state_if_leader();
}

void set_auto_follow(const bool enabled) {
  std::lock_guard lock(party_mutex);
  active_party.auto_follow = enabled;
}

bool return_to_lobby(const std::string_view reason) {
  std::vector<engine::netadr_t> targets;
  std::string return_payload;
  bool leader_now = false;
  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle) {
      return false;
    }
    leader_now = is_local_leader_locked();
    active_party.current_state = state::in_lobby;
    active_party.target_server.clear();
    for (auto &m : active_party.members) {
      m.ready = false;
    }
    if (leader_now) {
      collect_remote_targets_locked(targets);
      return_payload = "\\party\\" + hex_u64(active_party.party_id) + "\\reason\\" + sanitize(reason);
    }
  }

  logging::write("[party] returning to lobby (%.*s)", static_cast<int>(reason.size()), reason.data());
  if (leader_now) {
    send_to_targets(targets, "partyReturn", return_payload);
    broadcast_state_if_leader();
  }
  if (loader::unpacked()) {
    command::execute("disconnect");
  }
  return true;
}

info snapshot() {
  std::lock_guard lock(party_mutex);
  return active_party;
}

bool in_party() {
  std::lock_guard lock(party_mutex);
  return active_party.current_state != state::idle;
}

bool is_leader() {
  std::lock_guard lock(party_mutex);
  return is_local_leader_locked();
}

std::string serialize_state() {
  std::lock_guard lock(party_mutex);
  return serialize_state_locked();
}

bool handle_invite(const engine::netadr_t &from, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const auto id_it = fields.find("party");
  if (id_it == fields.end()) {
    return false;
  }
  invite_info inv{};
  inv.party_id = parse_hex_u64(id_it->second);
  if (const auto it = fields.find("leader_xuid"); it != fields.end()) {
    inv.leader_xuid = parse_hex_u64(it->second);
  }
  if (const auto it = fields.find("leader"); it != fields.end()) {
    inv.leader_name = it->second;
  }
  if (const auto it = fields.find("mode"); it != fields.end()) {
    inv.mode = it->second;
  }
  inv.leader_address = from;
  inv.leader_address_str = network::format_address(from);

  {
    std::lock_guard lock(party_mutex);
    latest_invite = inv;
    invite_pending = true;
  }
  logging::write("[party] received invite from %s (%s) - run party_accept or party_decline",
                 inv.leader_name.empty() ? "player" : inv.leader_name.c_str(), inv.leader_address_str.c_str());
  return true;
}

bool handle_join(const engine::netadr_t &from, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const auto xuid_it = fields.find("xuid");
  if (xuid_it == fields.end()) {
    return false;
  }
  const uint64_t xuid = parse_hex_u64(xuid_it->second);
  if (xuid == 0) {
    return false;
  }
  const std::string name = fields.count("name") ? sanitize(fields.at("name")) : "Player";
  const std::string from_str = network::format_address(from);

  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return false;
    }
    if (const auto pid_it = fields.find("party"); pid_it != fields.end()) {
      const uint64_t req_id = parse_hex_u64(pid_it->second);
      if (req_id != 0 && req_id != active_party.party_id) {
        return false;
      }
    }
    const auto now = std::chrono::steady_clock::now();
    for (auto &m : active_party.members) {
      if (m.xuid == xuid) {
        m.name = name;
        m.address = from;
        m.address_str = from_str;
        m.last_seen = now;
        goto joined;
      }
    }
    if (active_party.members.size() >= active_party.max_members) {
      logging::write("[party] rejected join from %s: party is full (%zu/%zu)", name.c_str(),
                     active_party.members.size(), active_party.max_members);
      return true;
    }
    member m{};
    m.xuid = xuid;
    m.name = name;
    m.address = from;
    m.address_str = from_str;
    m.is_leader = false;
    m.ready = false;
    m.is_local = (xuid == steam::user_id());
    m.last_seen = now;
    active_party.members.push_back(std::move(m));
  }

joined:
  logging::write("[party] %s (%s) joined the party", name.c_str(), from_str.c_str());
  broadcast_state_if_leader();
  return true;
}

bool handle_leave(const engine::netadr_t & /*from*/, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const uint64_t xuid = fields.count("xuid") ? parse_hex_u64(fields.at("xuid")) : 0;
  bool should_broadcast = false;

  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle) {
      return false;
    }
    if (xuid == active_party.leader_xuid || xuid == steam::user_id()) {
      logging::write("[party] party ended or removed from party");
      active_party = info{};
      active_party.max_members = default_max_members();
      leader_address = engine::netadr_t{};
      has_leader_address = false;
      return true;
    }
    const size_t before = active_party.members.size();
    active_party.members.erase(
        std::remove_if(active_party.members.begin(), active_party.members.end(),
                       [&](const member &m) { return m.xuid == xuid; }),
        active_party.members.end());
    should_broadcast = is_local_leader_locked() && active_party.members.size() != before;
  }

  if (should_broadcast) {
    broadcast_state_if_leader();
  }
  return true;
}

bool handle_ready(const engine::netadr_t & /*from*/, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const auto xuid_it = fields.find("xuid");
  const auto rdy_it = fields.find("ready");
  if (xuid_it == fields.end() || rdy_it == fields.end()) {
    return false;
  }
  const uint64_t xuid = parse_hex_u64(xuid_it->second);
  const bool ready = (rdy_it->second == "1" || to_lower(rdy_it->second) == "true");
  bool everyone_ready = false;
  std::string member_name;

  {
    std::lock_guard lock(party_mutex);
    if (!is_local_leader_locked()) {
      return false;
    }
    bool found = false;
    for (auto &m : active_party.members) {
      if (m.xuid == xuid) {
        m.ready = ready;
        member_name = m.name;
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
    everyone_ready = all_ready_locked();
  }

  logging::write("[party] %s is now %s", member_name.c_str(), ready ? "READY" : "not ready");
  if (everyone_ready) {
    logging::write("[party] all party members are READY");
  }
  broadcast_state_if_leader();
  return true;
}

bool handle_state(const engine::netadr_t &from, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const auto pid_it = fields.find("party");
  const auto leader_it = fields.find("leader");
  if (pid_it == fields.end() || leader_it == fields.end()) {
    return false;
  }

  std::lock_guard lock(party_mutex);
  active_party.party_id = parse_hex_u64(pid_it->second);
  active_party.leader_xuid = parse_hex_u64(leader_it->second);
  if (const auto st_it = fields.find("state"); st_it != fields.end()) {
    active_party.current_state = parse_state(st_it->second);
  } else {
    active_party.current_state = state::in_lobby;
  }
  if (const auto srv_it = fields.find("server"); srv_it != fields.end()) {
    active_party.target_server = srv_it->second;
  } else {
    active_party.target_server.clear();
  }
  if (const auto mem_it = fields.find("members"); mem_it != fields.end()) {
    parse_members_blob(mem_it->second, active_party.leader_xuid, from, active_party.members);
  }
  if (active_party.leader_xuid != steam::user_id()) {
    leader_address = from;
    has_leader_address = true;
  }
  return true;
}

bool handle_follow(const engine::netadr_t &from, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const auto srv_it = fields.find("server");
  if (srv_it == fields.end() || srv_it->second.empty()) {
    return false;
  }
  const std::string server = srv_it->second;
  bool should_connect = false;
  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle || is_local_leader_locked()) {
      return false;
    }
    if (const auto pid_it = fields.find("party"); pid_it != fields.end()) {
      const uint64_t pid = parse_hex_u64(pid_it->second);
      if (active_party.party_id != 0 && pid != 0 && pid != active_party.party_id) {
        return false;
      }
      if (active_party.party_id == 0) {
        active_party.party_id = pid;
      }
    }
    leader_address = from;
    has_leader_address = true;
    active_party.target_server = server;
    active_party.current_state = state::in_match;
    should_connect = active_party.auto_follow;
  }

  logging::write("[party] following leader to %s", server.c_str());
  if (should_connect) {
    return network::connect_to(server);
  }
  return true;
}

bool handle_return(const engine::netadr_t & /*from*/, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const std::string reason = fields.count("reason") ? fields.at("reason") : "leader returned to lobby";
  {
    std::lock_guard lock(party_mutex);
    if (active_party.current_state == state::idle) {
      return false;
    }
    if (const auto pid_it = fields.find("party"); pid_it != fields.end()) {
      const uint64_t pid = parse_hex_u64(pid_it->second);
      if (active_party.party_id != 0 && pid != 0 && pid != active_party.party_id) {
        return false;
      }
    }
    active_party.current_state = state::in_lobby;
    active_party.target_server.clear();
    for (auto &m : active_party.members) {
      m.ready = false;
    }
  }
  logging::write("[party] returned to lobby (%s)", reason.c_str());
  if (loader::unpacked()) {
    command::execute("disconnect");
  }
  return true;
}

REGISTER_COMPONENT(component)
} // namespace party
