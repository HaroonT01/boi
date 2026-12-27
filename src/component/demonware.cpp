#include "demonware.hpp"

#include "../demonware/services/bd_core_services.hpp"
#include "../demonware/services/bd_storage.hpp"
#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"
#include "command.hpp"

#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace demonware {
namespace {
struct virtual_socket_state {
  tcp_server *tcp{nullptr};
  udp_server *udp{nullptr};
  bool non_blocking{false};
  uint16_t remote_port{3074};
};

std::mutex socket_mutex;
std::unordered_map<SOCKET, virtual_socket_state> socket_map;
thread_local int tls_wsa_error = 0;
thread_local bool tls_has_wsa_error = false;

bool equals_ci(const std::string_view a, const std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

// BO1 splits Winsock ordinals across WSOCK32.dll and WS2_32.dll.
// Note that ioctlsocket has DIFFERENT ordinals in the two DLLs:
//   WSOCK32.dll #12 = ioctlsocket  (#10 = inet_addr, #11 = inet_ntoa)
//   WS2_32.dll  #10 = ioctlsocket  (#11 = inet_addr, #12 = inet_ntoa)
void *orig_winsock(const char *ordinal) {
  if (void *p = hook::original_import("ws2_32.dll", ordinal)) {
    return p;
  }
  return hook::original_import("wsock32.dll", ordinal);
}

void *orig_ioctlsocket() {
  if (void *p = hook::original_import("ws2_32.dll", "#10")) {
    return p;
  }
  return hook::original_import("wsock32.dll", "#12");
}

uint32_t to_network_ip(const uint32_t host_ip) {
  return ((host_ip & 0xFFU) << 24) | ((host_ip & 0xFF00U) << 8) | ((host_ip & 0xFF0000U) >> 8) |
         ((host_ip & 0xFF000000U) >> 24);
}

uint16_t swap16(const uint16_t v) { return static_cast<uint16_t>((v << 8) | (v >> 8)); }

void set_virtual_wsa_error(const int err) {
  tls_wsa_error = err;
  tls_has_wsa_error = true;
  using fn = void(WINAPI *)(int);
  if (const auto orig = reinterpret_cast<fn>(orig_winsock("#112"))) {
    orig(err);
  }
}

void clear_virtual_wsa_error() {
  tls_wsa_error = 0;
  tls_has_wsa_error = false;
}

tcp_server *find_tcp_server(const uint32_t net_ip) {
  const uint32_t host_ip = to_network_ip(net_ip);
  if (host_ip == auth_virtual_ip) {
    return &auth();
  }
  if (host_ip == lobby_virtual_ip) {
    return &lobby();
  }
  return nullptr;
}

udp_server *find_udp_server(const uint32_t net_ip) {
  const uint32_t host_ip = to_network_ip(net_ip);
  if (host_ip == stun_virtual_ip) {
    return &stun();
  }
  return nullptr;
}

bool fd_contains(const fd_set *set, const SOCKET s) {
  if (!set) {
    return false;
  }
  for (u_int i = 0; i < set->fd_count; ++i) {
    if (set->fd_array[i] == s) {
      return true;
    }
  }
  return false;
}

void fd_add(fd_set *set, const SOCKET s) {
  if (!set || set->fd_count >= FD_SETSIZE || fd_contains(set, s)) {
    return;
  }
  set->fd_array[set->fd_count++] = s;
}

struct hostent *WINAPI hook_gethostbyname(const char *name) {
  if (name) {
    const uint32_t vip = resolve_virtual_ip(name);
    if (vip != 0) {
      thread_local hostent entry{};
      thread_local char *aliases[1] = {nullptr};
      thread_local in_addr addr{};
      thread_local char *addr_list[2] = {nullptr, nullptr};
      thread_local char host_copy[128]{};

      std::strncpy(host_copy, name, sizeof(host_copy) - 1);
      addr.s_addr = to_network_ip(vip);
      addr_list[0] = reinterpret_cast<char *>(&addr);
      addr_list[1] = nullptr;

      entry.h_name = host_copy;
      entry.h_aliases = aliases;
      entry.h_addrtype = AF_INET;
      entry.h_length = sizeof(in_addr);
      entry.h_addr_list = addr_list;

      logging::write("[dw] gethostbyname(%s) -> virtual %u.%u.%u.%u", name, (vip >> 24) & 0xFF, (vip >> 16) & 0xFF,
                     (vip >> 8) & 0xFF, vip & 0xFF);
      clear_virtual_wsa_error();
      return &entry;
    }
  }
  using fn = struct hostent *(WINAPI *)(const char *);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#52"));
  clear_virtual_wsa_error();
  return orig ? orig(name) : nullptr;
}

int WINAPI hook_connect(const SOCKET s, const struct sockaddr *name, const int namelen) {
  if (name && namelen >= static_cast<int>(sizeof(sockaddr_in)) && name->sa_family == AF_INET) {
    const auto *sin = reinterpret_cast<const sockaddr_in *>(name);
    if (tcp_server *srv = find_tcp_server(sin->sin_addr.s_addr)) {
      bool non_blocking = false;
      {
        std::lock_guard lock(socket_mutex);
        auto &state = socket_map[s];
        state.tcp = srv;
        state.udp = nullptr;
        state.remote_port = swap16(sin->sin_port);
        non_blocking = state.non_blocking;
      }
      logging::write("[dw] virtual TCP connect -> %s:%u", srv->name().c_str(), swap16(sin->sin_port));
      if (non_blocking) {
        set_virtual_wsa_error(WSAEWOULDBLOCK);
        return SOCKET_ERROR;
      }
      clear_virtual_wsa_error();
      return 0;
    }
  }
  using fn = int(WINAPI *)(SOCKET, const struct sockaddr *, int);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#4"));
  clear_virtual_wsa_error();
  return orig ? orig(s, name, namelen) : SOCKET_ERROR;
}

int WINAPI hook_ioctlsocket(const SOCKET s, const long cmd, u_long *argp) {
  if (cmd == static_cast<long>(FIONBIO) && argp) {
    std::lock_guard lock(socket_mutex);
    socket_map[s].non_blocking = (*argp != 0);
  }
  using fn = int(WINAPI *)(SOCKET, long, u_long *);
  const auto orig = reinterpret_cast<fn>(orig_ioctlsocket());
  clear_virtual_wsa_error();
  return orig ? orig(s, cmd, argp) : 0;
}

int WINAPI hook_send(const SOCKET s, const char *buf, const int len, const int flags) {
  tcp_server *srv = nullptr;
  {
    std::lock_guard lock(socket_mutex);
    const auto it = socket_map.find(s);
    if (it != socket_map.end()) {
      srv = it->second.tcp;
    }
  }
  if (srv) {
    if (buf && len > 0) {
      srv->handle_input(reinterpret_cast<const uint8_t *>(buf), static_cast<size_t>(len));
    }
    clear_virtual_wsa_error();
    return len;
  }
  using fn = int(WINAPI *)(SOCKET, const char *, int, int);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#19"));
  clear_virtual_wsa_error();
  return orig ? orig(s, buf, len, flags) : SOCKET_ERROR;
}

int WINAPI hook_recv(const SOCKET s, char *buf, const int len, const int flags) {
  tcp_server *srv = nullptr;
  bool non_blocking = false;
  {
    std::lock_guard lock(socket_mutex);
    const auto it = socket_map.find(s);
    if (it != socket_map.end()) {
      srv = it->second.tcp;
      non_blocking = it->second.non_blocking;
    }
  }
  if (srv) {
    const size_t got = srv->read_output(reinterpret_cast<uint8_t *>(buf), len > 0 ? static_cast<size_t>(len) : 0);
    if (got == 0) {
      set_virtual_wsa_error(non_blocking ? WSAEWOULDBLOCK : WSAETIMEDOUT);
      return SOCKET_ERROR;
    }
    clear_virtual_wsa_error();
    return static_cast<int>(got);
  }
  using fn = int(WINAPI *)(SOCKET, char *, int, int);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#16"));
  clear_virtual_wsa_error();
  return orig ? orig(s, buf, len, flags) : SOCKET_ERROR;
}

int WINAPI hook_sendto(const SOCKET s, const char *buf, const int len, const int flags, const struct sockaddr *to,
                       const int tolen) {
  if (to && tolen >= static_cast<int>(sizeof(sockaddr_in)) && to->sa_family == AF_INET) {
    const auto *sin = reinterpret_cast<const sockaddr_in *>(to);
    if (udp_server *srv = find_udp_server(sin->sin_addr.s_addr)) {
      {
        std::lock_guard lock(socket_mutex);
        socket_map[s].udp = srv;
      }
      if (buf && len > 0) {
        srv->handle_datagram(0x0100007FU, swap16(sin->sin_port), reinterpret_cast<const uint8_t *>(buf),
                             static_cast<size_t>(len));
      }
      clear_virtual_wsa_error();
      return len;
    }
  }
  using fn = int(WINAPI *)(SOCKET, const char *, int, int, const struct sockaddr *, int);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#20"));
  clear_virtual_wsa_error();
  return orig ? orig(s, buf, len, flags, to, tolen) : SOCKET_ERROR;
}

int WINAPI hook_recvfrom(const SOCKET s, char *buf, const int len, const int flags, struct sockaddr *from,
                         int *fromlen) {
  udp_server *srv = nullptr;
  {
    std::lock_guard lock(socket_mutex);
    const auto it = socket_map.find(s);
    if (it != socket_map.end()) {
      srv = it->second.udp;
    }
  }
  if (srv) {
    udp_datagram dgram;
    if (srv->pop_datagram(dgram)) {
      const size_t copy_len = std::min<size_t>(dgram.payload.size(), len > 0 ? static_cast<size_t>(len) : 0);
      if (copy_len > 0 && buf) {
        std::memcpy(buf, dgram.payload.data(), copy_len);
      }
      if (from && fromlen && *fromlen >= static_cast<int>(sizeof(sockaddr_in))) {
        auto *sin = reinterpret_cast<sockaddr_in *>(from);
        std::memset(sin, 0, sizeof(*sin));
        sin->sin_family = AF_INET;
        sin->sin_addr.s_addr = to_network_ip(dgram.remote_ip);
        sin->sin_port = swap16(dgram.remote_port);
        *fromlen = sizeof(sockaddr_in);
      }
      clear_virtual_wsa_error();
      return static_cast<int>(copy_len);
    }
  }
  using fn = int(WINAPI *)(SOCKET, char *, int, int, struct sockaddr *, int *);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#17"));
  clear_virtual_wsa_error();
  return orig ? orig(s, buf, len, flags, from, fromlen) : SOCKET_ERROR;
}

int WINAPI hook_select(const int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
                       const struct timeval *timeout) {
  fd_set real_r{}, real_w{}, real_e{}, virt_r{}, virt_w{};
  bool has_virtual = false;
  bool has_real = false;

  auto classify = [&](fd_set *src, fd_set &real_out, fd_set &virt_out, const bool check_read, const bool check_write) {
    if (!src) {
      return;
    }
    std::lock_guard lock(socket_mutex);
    for (u_int i = 0; i < src->fd_count; ++i) {
      const SOCKET s = src->fd_array[i];
      const auto it = socket_map.find(s);
      if (it != socket_map.end() && (it->second.tcp || it->second.udp)) {
        has_virtual = true;
        if (check_read) {
          const bool ready = (it->second.tcp && it->second.tcp->has_pending_output()) ||
                             (it->second.udp && it->second.udp->has_pending_output());
          if (ready) {
            fd_add(&virt_out, s);
          }
        } else if (check_write && it->second.tcp) {
          fd_add(&virt_out, s);
        }
      } else {
        has_real = true;
        fd_add(&real_out, s);
      }
    }
  };

  classify(readfds, real_r, virt_r, true, false);
  classify(writefds, real_w, virt_w, false, true);
  if (exceptfds) {
    std::lock_guard lock(socket_mutex);
    for (u_int i = 0; i < exceptfds->fd_count; ++i) {
      const SOCKET s = exceptfds->fd_array[i];
      const auto it = socket_map.find(s);
      if (it != socket_map.end() && (it->second.tcp || it->second.udp)) {
        has_virtual = true;
      } else {
        has_real = true;
        fd_add(&real_e, s);
      }
    }
  }

  if (!has_virtual) {
    using fn = int(WINAPI *)(int, fd_set *, fd_set *, fd_set *, const struct timeval *);
    const auto orig = reinterpret_cast<fn>(orig_winsock("#18"));
    clear_virtual_wsa_error();
    return orig ? orig(nfds, readfds, writefds, exceptfds, timeout) : 0;
  }

  int total_ready = static_cast<int>(virt_r.fd_count + virt_w.fd_count);
  if (has_real) {
    using fn = int(WINAPI *)(int, fd_set *, fd_set *, fd_set *, const struct timeval *);
    const auto orig = reinterpret_cast<fn>(orig_winsock("#18"));
    timeval zero_tv{0, 0};
    const timeval *tv = (total_ready > 0) ? &zero_tv : timeout;
    const int real_ready = orig ? orig(nfds, readfds ? &real_r : nullptr, writefds ? &real_w : nullptr,
                                       exceptfds ? &real_e : nullptr, tv)
                                : 0;
    if (real_ready > 0) {
      total_ready += real_ready;
    }
  }

  if (readfds) {
    readfds->fd_count = 0;
    for (u_int i = 0; i < virt_r.fd_count; ++i) {
      fd_add(readfds, virt_r.fd_array[i]);
    }
    for (u_int i = 0; i < real_r.fd_count; ++i) {
      fd_add(readfds, real_r.fd_array[i]);
    }
  }
  if (writefds) {
    writefds->fd_count = 0;
    for (u_int i = 0; i < virt_w.fd_count; ++i) {
      fd_add(writefds, virt_w.fd_array[i]);
    }
    for (u_int i = 0; i < real_w.fd_count; ++i) {
      fd_add(writefds, real_w.fd_array[i]);
    }
  }
  if (exceptfds) {
    exceptfds->fd_count = 0;
    for (u_int i = 0; i < real_e.fd_count; ++i) {
      fd_add(exceptfds, real_e.fd_array[i]);
    }
  }

  clear_virtual_wsa_error();
  return total_ready;
}

int WINAPI hook_closesocket(const SOCKET s) {
  {
    std::lock_guard lock(socket_mutex);
    socket_map.erase(s);
  }
  using fn = int(WINAPI *)(SOCKET);
  const auto orig = reinterpret_cast<fn>(orig_winsock("#3"));
  clear_virtual_wsa_error();
  return orig ? orig(s) : 0;
}

int WINAPI hook_wsa_get_last_error() {
  if (tls_has_wsa_error) {
    return tls_wsa_error;
  }
  using fn = int(WINAPI *)();
  const auto orig = reinterpret_cast<fn>(orig_winsock("#111"));
  return orig ? orig() : 0;
}

void WINAPI hook_wsa_set_last_error(const int err) {
  tls_wsa_error = err;
  tls_has_wsa_error = true;
  using fn = void(WINAPI *)(int);
  if (const auto orig = reinterpret_cast<fn>(orig_winsock("#112"))) {
    orig(err);
  }
}

int WINAPI hook_wsa_fd_is_set(const SOCKET fd, fd_set *set) { return fd_contains(set, fd) ? 1 : 0; }

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_start() override {
    static std::once_flag init_once;
    std::call_once(init_once, [] { register_default_services(lobby()); });
  }

  void *load_import(const std::string_view library, const std::string_view function) override {
    const bool is_wsock32 = equals_ci(library, "wsock32.dll");
    const bool is_ws2_32 = equals_ci(library, "ws2_32.dll");
    if (!is_wsock32 && !is_ws2_32) {
      return nullptr;
    }
    if (function == "#3")
      return reinterpret_cast<void *>(hook_closesocket);
    if (function == "#4")
      return reinterpret_cast<void *>(hook_connect);
    if ((is_wsock32 && function == "#12") || (is_ws2_32 && function == "#10"))
      return reinterpret_cast<void *>(hook_ioctlsocket);
    if (function == "#16")
      return reinterpret_cast<void *>(hook_recv);
    if (function == "#17")
      return reinterpret_cast<void *>(hook_recvfrom);
    if (function == "#18")
      return reinterpret_cast<void *>(hook_select);
    if (function == "#19")
      return reinterpret_cast<void *>(hook_send);
    if (function == "#20")
      return reinterpret_cast<void *>(hook_sendto);
    if (function == "#52")
      return reinterpret_cast<void *>(hook_gethostbyname);
    if (function == "#111")
      return reinterpret_cast<void *>(hook_wsa_get_last_error);
    if (function == "#112")
      return reinterpret_cast<void *>(hook_wsa_set_last_error);
    if (function == "#151")
      return reinterpret_cast<void *>(hook_wsa_fd_is_set);
    return nullptr;
  }

  void post_unpack() override {
    logging::write("[dw] local Demonware servers ready (auth=127.0.0.2, lobby=127.0.0.3, stun=127.0.0.4)");

    command::add("dw_status", [] {
      logging::write("[dw] auth=%u, lobby_handshake=%s, tasks=%u, stun=%u, storage=%s", auth().auth_count(),
                     lobby().handshake_complete() ? "yes" : "no", lobby().tasks_handled(), stun().packets_handled(),
                     storage_root().string().c_str());
    });

    command::add("dw_storage", [] {
      const auto files = bd_storage::list_local_files();
      for (const auto &f : files) {
        logging::write("[dw/storage] %s", f.c_str());
      }
      logging::write("[dw/storage] %zu file(s)", files.size());
    });
  }

  void pre_destroy() override {
    std::lock_guard lock(socket_mutex);
    socket_map.clear();
    auth().reset();
    lobby().reset();
    stun().reset();
  }
};
} // namespace

uint32_t resolve_virtual_ip(const std::string_view hostname) {
  const std::string lower = to_lower(hostname);
  if (lower.find("demonware.net") == std::string::npos) {
    return 0;
  }
  if (lower.find("auth") != std::string::npos) {
    return auth_virtual_ip;
  }
  if (lower.find("lsg") != std::string::npos || lower.find("lobby") != std::string::npos) {
    return lobby_virtual_ip;
  }
  if (lower.find("stun") != std::string::npos) {
    return stun_virtual_ip;
  }
  return 0;
}

auth_server &auth() {
  static auth_server instance(auth_virtual_ip);
  return instance;
}

lobby_server &lobby() {
  static lobby_server instance(lobby_virtual_ip);
  return instance;
}

stun_server &stun() {
  static stun_server instance(stun_virtual_ip);
  return instance;
}

REGISTER_COMPONENT(component)
} // namespace demonware
