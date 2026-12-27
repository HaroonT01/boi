#include "network.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"
#include "party.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace network {
namespace {
std::mutex net_mutex;
std::unordered_map<std::string, std::vector<oob_callback>> client_handlers;
std::unordered_map<std::string, std::vector<oob_callback>> server_handlers;
std::string saved_target;

uintptr_t orig_cl_oob = 0;
void (*orig_svc_oob)(engine::netadr_t from, void *msg) = nullptr;

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

uint16_t to_net16(const uint16_t host) { return static_cast<uint16_t>((host << 8) | (host >> 8)); }
uint16_t to_host16(const uint16_t net) { return static_cast<uint16_t>((net << 8) | (net >> 8)); }

bool parse_ipv4_literal(const std::string_view host, uint8_t out_ip[4]) {
  unsigned octets[4]{};
  size_t pos = 0;
  for (int i = 0; i < 4; ++i) {
    if (pos >= host.size()) {
      return false;
    }
    const size_t dot = (i < 3) ? host.find('.', pos) : host.size();
    if (dot == std::string_view::npos || dot == pos || dot - pos > 3) {
      return false;
    }
    unsigned val = 0;
    for (size_t k = pos; k < dot; ++k) {
      if (host[k] < '0' || host[k] > '9') {
        return false;
      }
      val = val * 10U + static_cast<unsigned>(host[k] - '0');
    }
    if (val > 255U) {
      return false;
    }
    octets[i] = val;
    pos = dot + 1;
  }
  if (pos != host.size() + 1) {
    return false;
  }
  for (int i = 0; i < 4; ++i) {
    out_ip[i] = static_cast<uint8_t>(octets[i]);
  }
  return true;
}

bool parse_port(const std::string_view port_str, uint16_t &out_port) {
  if (port_str.empty() || port_str.size() > 5) {
    return false;
  }
  unsigned val = 0;
  for (const char c : port_str) {
    if (c < '0' || c > '9') {
      return false;
    }
    val = val * 10U + static_cast<unsigned>(c - '0');
  }
  if (val == 0 || val > 65535U) {
    return false;
  }
  out_port = static_cast<uint16_t>(val);
  return true;
}

bool dispatch_map(const std::unordered_map<std::string, std::vector<oob_callback>> &table, const engine::netadr_t &from) {
  const command::params args;
  if (args.size() == 0) {
    return false;
  }
  const std::string key = to_lower(args.get(0));
  std::vector<oob_callback> callbacks;
  {
    std::lock_guard lock(net_mutex);
    const auto it = table.find(key);
    if (it != table.end()) {
      callbacks = it->second;
    }
  }
  bool consumed = false;
  for (const auto &cb : callbacks) {
    if (cb && cb(from, args)) {
      consumed = true;
    }
  }
  return consumed;
}

extern "C" bool __cdecl handle_cl_oob_cpp(const int local_client, void *msg, const engine::netadr_t *from) {
  return from ? dispatch_client_oob(local_client, *from, msg) : false;
}

// Preserves BO1's LTCG register ABI for CL_ConnectionlessPacket:
//   eax = localClientNum, [esp+4..+19] = netadr_t (16 bytes), [esp+20] = msg_t*, [esp+24] = int time.
__attribute__((naked)) void cl_oob_stub() {
  asm volatile(
      "pushl %%eax\n\t"
      "leal 8(%%esp), %%edx\n\t"
      "movl 24(%%esp), %%ecx\n\t"
      "pushl %%edx\n\t"
      "pushl %%ecx\n\t"
      "pushl %%eax\n\t"
      "call %P0\n\t"
      "addl $12, %%esp\n\t"
      "popl %%edx\n\t"
      "testb %%al, %%al\n\t"
      "jnz 1f\n\t"
      "movl %%edx, %%eax\n\t"
      "jmp *%1\n\t"
      "1:\n\t"
      "movb $1, %%al\n\t"
      "ret\n\t"
      :
      : "i"(handle_cl_oob_cpp), "m"(orig_cl_oob));
}

void svc_oob_stub(const engine::netadr_t from, void *msg) {
  if (dispatch_server_oob(from, msg)) {
    return;
  }
  if (orig_svc_oob) {
    orig_svc_oob(from, msg);
  }
}

bool text_patches_disabled() { return GetEnvironmentVariableW(L"BO1_CLIENT_NO_TEXT_PATCH", nullptr, 0) != 0; }

void register_default_oob_observers() {
  on("infoResponse", [](const engine::netadr_t &from, const command::params &args) {
    const auto info = parse_info_string(args.join(1));
    const auto get = [&](const char *k) -> const char * {
      const auto it = info.find(k);
      return it != info.end() ? it->second.c_str() : "?";
    };
    logging::write("[net] infoResponse from %s: host=\"%s\" map=%s gametype=%s players=%s/%s",
                   format_address(from).c_str(), get("hostname"), get("mapname"), get("gametype"), get("clients"),
                   get("sv_maxclients"));
    return false;
  });

  on("statusResponse", [](const engine::netadr_t &from, const command::params &args) {
    const auto info = parse_info_string(args.join(1));
    const auto it = info.find("mapname");
    logging::write("[net] statusResponse from %s (map=%s, %zu keys)", format_address(from).c_str(),
                   it != info.end() ? it->second.c_str() : "?", info.size());
    return false;
  });
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    const engine::parts &parts = engine::find();
    register_default_oob_observers();

    if (parts.network_complete() && !text_patches_disabled()) {
      orig_cl_oob = parts.cl_connectionless_packet;
      orig_svc_oob = parts.svc_connectionless_packet;

      int cl_hooked = 0;
      for (const uintptr_t site : parts.cl_oob_calls) {
        if (hook::call(site, reinterpret_cast<void *>(cl_oob_stub))) {
          ++cl_hooked;
        }
      }
      int svc_hooked = 0;
      for (const uintptr_t site : parts.svc_oob_calls) {
        if (hook::call(site, reinterpret_cast<void *>(svc_oob_stub))) {
          ++svc_hooked;
        }
      }
      logging::write("[net] hooked CL_ConnectionlessPacket (%d/%zu) and SVC_ConnectionlessPacket (%d/%zu)", cl_hooked,
                     parts.cl_oob_calls.size(), svc_hooked, parts.svc_oob_calls.size());
    }

    command::add("client_connect", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[net] usage: client_connect <ip[:port]>");
        return;
      }
      connect_to(args.get(1));
    });

    command::add("client_reconnect", [] {
      const std::string target = last_target();
      if (target.empty()) {
        logging::write("[net] no previous server address");
        return;
      }
      connect_to(target);
    });

    command::add("client_getinfo", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[net] usage: client_getinfo <ip[:port]>");
        return;
      }
      engine::netadr_t adr{};
      if (!parse_address(args.get(1), adr)) {
        logging::write("[net] invalid address: %s", args.get(1));
        return;
      }
      send(adr, "getinfo", "bo1client");
      logging::write("[net] sent getinfo to %s", format_address(adr).c_str());
    });

    command::add("client_getstatus", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[net] usage: client_getstatus <ip[:port]>");
        return;
      }
      engine::netadr_t adr{};
      if (!parse_address(args.get(1), adr)) {
        logging::write("[net] invalid address: %s", args.get(1));
        return;
      }
      send(adr, "getstatus");
      logging::write("[net] sent getstatus to %s", format_address(adr).c_str());
    });

    command::add("client_rcon", [](const command::params &args) {
      if (args.size() < 4) {
        logging::write("[net] usage: client_rcon <ip[:port]> <password> <command>");
        return;
      }
      engine::netadr_t adr{};
      if (!parse_address(args.get(1), adr)) {
        logging::write("[net] invalid address: %s", args.get(1));
        return;
      }
      const std::string body = std::string(args.get(2)) + " " + args.join(3);
      send(adr, "rcon", body);
      logging::write("[net] sent rcon command to %s", format_address(adr).c_str());
    });
  }
};
} // namespace

bool parse_address(std::string_view text, engine::netadr_t &out, const uint16_t default_port) {
  std::memset(&out, 0, sizeof(out));
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  if (text.empty()) {
    return false;
  }

  const std::string lower = to_lower(text);
  if (lower == "localhost") {
    out.type = engine::netadr_type::loopback;
    out.ip[0] = 127;
    out.ip[1] = 0;
    out.ip[2] = 0;
    out.ip[3] = 1;
    out.port = to_net16(default_port);
    return true;
  }

  std::string_view host = text;
  uint16_t port = default_port;
  const size_t colon = text.rfind(':');
  if (colon != std::string_view::npos) {
    if (!parse_port(text.substr(colon + 1), port)) {
      return false;
    }
    host = text.substr(0, colon);
  }

  if (to_lower(host) == "localhost") {
    out.type = engine::netadr_type::loopback;
    out.ip[0] = 127;
    out.ip[1] = 0;
    out.ip[2] = 0;
    out.ip[3] = 1;
    out.port = to_net16(port);
    return true;
  }

  uint8_t ip[4]{};
  if (parse_ipv4_literal(host, ip)) {
    std::memcpy(out.ip, ip, sizeof(ip));
    out.port = to_net16(port);
    out.type = engine::netadr_type::ip;
    return true;
  }

  const engine::parts &parts = engine::find();
  if (parts.net_string_to_adr) {
    const std::string copy(text);
    if (parts.net_string_to_adr(copy.c_str(), &out)) {
      if (out.port == 0) {
        out.port = to_net16(default_port);
      }
      return true;
    }
  }
  return false;
}

std::string format_address(const engine::netadr_t &adr) {
  if (adr.type == engine::netadr_type::loopback) {
    return "localhost:" + std::to_string(to_host16(adr.port));
  }
  if (adr.type != engine::netadr_type::ip && adr.type != engine::netadr_type::broadcast) {
    return "(invalid)";
  }
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u:%u", adr.ip[0], adr.ip[1], adr.ip[2], adr.ip[3], to_host16(adr.port));
  return buf;
}

bool send(const engine::netadr_t &target, const std::string_view cmd, const std::string_view data, const int sock) {
  const engine::parts &parts = engine::find();
  if (!parts.net_out_of_band_print || cmd.empty()) {
    return false;
  }
  std::string payload(cmd);
  if (!data.empty()) {
    payload.push_back(' ');
    payload.append(data);
  }
  return parts.net_out_of_band_print(sock, target, payload.c_str());
}

void on(const std::string_view cmd, oob_callback callback) {
  if (cmd.empty() || !callback) {
    return;
  }
  std::lock_guard lock(net_mutex);
  client_handlers[to_lower(cmd)].push_back(std::move(callback));
}

void on_server(const std::string_view cmd, oob_callback callback) {
  if (cmd.empty() || !callback) {
    return;
  }
  std::lock_guard lock(net_mutex);
  server_handlers[to_lower(cmd)].push_back(std::move(callback));
}

bool dispatch_client_oob(const int /*local_client*/, const engine::netadr_t &from, void * /*msg*/) {
  return dispatch_map(client_handlers, from);
}

bool dispatch_server_oob(const engine::netadr_t &from, void * /*msg*/) { return dispatch_map(server_handlers, from); }

std::unordered_map<std::string, std::string> parse_info_string(std::string_view text) {
  std::unordered_map<std::string, std::string> result;
  while (!text.empty() && (text.front() == '\r' || text.front() == '\n' || text.front() == ' ')) {
    text.remove_prefix(1);
  }
  if (!text.empty() && text.front() == '\\') {
    text.remove_prefix(1);
  }
  while (!text.empty()) {
    const size_t sep1 = text.find('\\');
    if (sep1 == std::string_view::npos) {
      break;
    }
    const std::string key(text.substr(0, sep1));
    text.remove_prefix(sep1 + 1);
    const size_t sep2 = text.find('\\');
    std::string_view val = (sep2 == std::string_view::npos) ? text : text.substr(0, sep2);
    while (!val.empty() && (val.back() == '\r' || val.back() == '\n')) {
      val.remove_suffix(1);
    }
    if (!key.empty()) {
      result[key] = std::string(val);
    }
    if (sep2 == std::string_view::npos) {
      break;
    }
    text.remove_prefix(sep2 + 1);
  }
  return result;
}

bool connect_to(const std::string_view address) {
  engine::netadr_t adr{};
  if (!parse_address(address, adr)) {
    logging::write("[net] invalid server address: %.*s", static_cast<int>(address.size()), address.data());
    return false;
  }
  const std::string formatted = format_address(adr);
  {
    std::lock_guard lock(net_mutex);
    saved_target = formatted;
  }
  logging::write("[net] connecting to %s", formatted.c_str());
  party::on_local_connect(formatted);
  if (loader::unpacked()) {
    send(adr, "getinfo", "bo1client");
    command::execute("connect " + formatted);
  }
  return true;
}

std::string last_target() {
  std::lock_guard lock(net_mutex);
  return saved_target;
}

REGISTER_COMPONENT(component)
} // namespace network
