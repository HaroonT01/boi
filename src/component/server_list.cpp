#include "server_list.hpp"

#include "../demonware/services/bd_storage.hpp"
#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "command.hpp"
#include "network.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace server_list {
namespace {
std::mutex list_mutex;
std::unordered_map<std::string, server_entry> entries;
engine::netadr_t master_adr{};
bool has_master = false;
std::atomic<uint32_t> challenge_seq{1};
std::atomic<bool> browser_open{false};

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

bool contains_ci(const std::string_view haystack, const std::string_view needle) {
  if (needle.empty()) {
    return true;
  }
  return to_lower(haystack).find(to_lower(needle)) != std::string::npos;
}

std::filesystem::path favorites_path() { return demonware::storage_root() / "favorites.txt"; }

void save_favorites_locked(const std::vector<std::string> &favs) {
  const auto path = favorites_path();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  for (const std::string &addr : favs) {
    out << addr << '\n';
  }
}

void probe_server(server_entry &entry) {
  entry.challenge = "bo1_" + std::to_string(challenge_seq.fetch_add(1, std::memory_order_relaxed));
  entry.ping_sent = std::chrono::steady_clock::now();
  if (loader::unpacked()) {
    network::send(entry.address, "getinfo", entry.challenge);
  }
}

int parse_int_or(const std::unordered_map<std::string, std::string> &map, const char *key, const int fallback) {
  const auto it = map.find(key);
  if (it == map.end() || it->second.empty()) {
    return fallback;
  }
  return std::atoi(it->second.c_str());
}

// ---- Optional lightweight Win32 Server Browser Window ----
constexpr int id_list = 101;
constexpr int id_btn_refresh = 102;
constexpr int id_btn_connect = 103;
constexpr int id_btn_close = 104;

void populate_listbox(const HWND list_hwnd) {
  SendMessageA(list_hwnd, LB_RESETCONTENT, 0, 0);
  const auto servers = snapshot();
  for (size_t i = 0; i < servers.size(); ++i) {
    const auto &s = servers[i];
    char row[256];
    std::snprintf(row, sizeof(row), "#%zu  [%dms]  %d/%d  %-16s  %-6s  %-24s  (%s)", i + 1,
                  s.ping_ms >= 0 ? s.ping_ms : 999, s.clients, s.max_clients,
                  s.mapname.empty() ? "?" : s.mapname.c_str(), s.gametype.empty() ? "?" : s.gametype.c_str(),
                  s.hostname.empty() ? s.address_str.c_str() : s.hostname.c_str(), s.address_str.c_str());
    SendMessageA(list_hwnd, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row));
  }
  if (servers.empty()) {
    SendMessageA(list_hwnd, LB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>("(No servers yet - use servers_add <ip:port> or servers_master <ip:port>)"));
  }
}

LRESULT CALLBACK browser_wnd_proc(const HWND hwnd, const UINT msg, const WPARAM wp, const LPARAM lp) {
  switch (msg) {
  case WM_CREATE: {
    const HWND list = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", "",
                                      WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 10, 10,
                                      660, 320, hwnd, reinterpret_cast<HMENU>(id_list), nullptr, nullptr);
    CreateWindowA("BUTTON", "Refresh", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 10, 340, 100, 28, hwnd,
                  reinterpret_cast<HMENU>(id_btn_refresh), nullptr, nullptr);
    CreateWindowA("BUTTON", "Connect", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 120, 340, 100, 28, hwnd,
                  reinterpret_cast<HMENU>(id_btn_connect), nullptr, nullptr);
    CreateWindowA("BUTTON", "Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 570, 340, 100, 28, hwnd,
                  reinterpret_cast<HMENU>(id_btn_close), nullptr, nullptr);
    populate_listbox(list);
    SetTimer(hwnd, 1, 1000, nullptr);
    return 0;
  }
  case WM_TIMER: {
    populate_listbox(GetDlgItem(hwnd, id_list));
    return 0;
  }
  case WM_COMMAND: {
    const int id = LOWORD(wp);
    const int code = HIWORD(wp);
    if (id == id_btn_refresh) {
      refresh();
      populate_listbox(GetDlgItem(hwnd, id_list));
    } else if (id == id_btn_connect || (id == id_list && code == LBN_DBLCLK)) {
      const LRESULT sel = SendMessageA(GetDlgItem(hwnd, id_list), LB_GETCURSEL, 0, 0);
      if (sel >= 0) {
        join_index(static_cast<size_t>(sel) + 1);
      }
    } else if (id == id_btn_close) {
      DestroyWindow(hwnd);
    }
    return 0;
  }
  case WM_DESTROY:
    KillTimer(hwnd, 1);
    PostQuitMessage(0);
    return 0;
  default:
    return DefWindowProcA(hwnd, msg, wp, lp);
  }
}

void run_browser_window() {
  static constexpr const char *cls_name = "BO1ClientServerBrowser";
  WNDCLASSA wc{};
  wc.lpfnWndProc = browser_wnd_proc;
  wc.hInstance = GetModuleHandleA(nullptr);
  wc.lpszClassName = cls_name;
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  RegisterClassA(&wc);

  const char *title =
      game::identify().which == game::mode::singleplayer ? "BO1 Client - SP / Zombies Server Browser"
                                                         : "BO1 Client - Multiplayer Server Browser";
  const HWND hwnd = CreateWindowExA(0, cls_name, title, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                    CW_USEDEFAULT, CW_USEDEFAULT, 696, 412, nullptr, nullptr, wc.hInstance, nullptr);
  if (hwnd) {
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg{};
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
  }
  browser_open.store(false, std::memory_order_release);
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    char env_master[128]{};
    const DWORD len = GetEnvironmentVariableA("BO1_CLIENT_MASTER", env_master, sizeof(env_master));
    if (len > 0 && len < sizeof(env_master)) {
      set_master(std::string_view(env_master, len));
    }

    for (const std::string &fav : load_favorites()) {
      engine::netadr_t adr{};
      if (network::parse_address(fav, adr)) {
        upsert_target(adr, true);
      }
    }

    network::on("infoResponse", [](const engine::netadr_t &from, const command::params &args) {
      handle_info_response(from, args.join(1));
      return false;
    });

    network::on("getserversResponse", [](const engine::netadr_t & /*from*/, const command::params &args) {
      const std::string raw = args.join(1);
      handle_getservers_response(reinterpret_cast<const uint8_t *>(raw.data()), raw.size());
      return true;
    });

    command::add("servers_refresh", [] { refresh(); });
    command::add("servers_list", [](const command::params &args) {
      const std::string filter = args.size() > 1 ? args.join(1) : "";
      const auto servers = snapshot(filter);
      logging::write("[servers] #  Ping  Players  Map               Mode   Hostname                 Address");
      for (size_t i = 0; i < servers.size(); ++i) {
        const auto &s = servers[i];
        logging::write("[servers] %-2zu %-5d %2d/%-4d %-17s %-6s %-24s %s%s", i + 1, s.ping_ms, s.clients, s.max_clients,
                       s.mapname.empty() ? "?" : s.mapname.c_str(), s.gametype.empty() ? "?" : s.gametype.c_str(),
                       s.hostname.empty() ? "(no reply)" : s.hostname.c_str(), s.address_str.c_str(),
                       s.favorite ? " [fav]" : "");
      }
      logging::write("[servers] %zu server(s) listed", servers.size());
    });
    command::add("servers_join", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[servers] usage: servers_join <index>");
        return;
      }
      const int idx = std::atoi(args.get(1));
      if (idx <= 0 || !join_index(static_cast<size_t>(idx))) {
        logging::write("[servers] invalid server index: %s", args.get(1));
      }
    });
    command::add("servers_add", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[servers] usage: servers_add <ip[:port]>");
        return;
      }
      if (add_favorite(args.get(1))) {
        logging::write("[servers] added favorite %s", args.get(1));
      } else {
        logging::write("[servers] invalid address: %s", args.get(1));
      }
    });
    command::add("servers_remove", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[servers] usage: servers_remove <ip[:port]>");
        return;
      }
      if (remove_favorite(args.get(1))) {
        logging::write("[servers] removed favorite %s", args.get(1));
      } else {
        logging::write("[servers] favorite not found: %s", args.get(1));
      }
    });
    command::add("servers_master", [](const command::params &args) {
      if (args.size() < 2) {
        const std::string current = master_address_string();
        logging::write("[servers] master = %s", current.empty() ? "(not set)" : current.c_str());
        return;
      }
      if (set_master(args.get(1))) {
        logging::write("[servers] master set to %s", master_address_string().c_str());
      } else {
        logging::write("[servers] invalid master address: %s", args.get(1));
      }
    });
    command::add("servers_browser", [] { open_browser_window(); });
  }
};
} // namespace

std::vector<engine::netadr_t> parse_getservers_response(const uint8_t *data, const size_t len) {
  std::vector<engine::netadr_t> out;
  if (!data || len < 7) {
    return out;
  }
  size_t i = 0;
  while (i < len && data[i] != '\\') {
    ++i;
  }
  while (i + 7 <= len && data[i] == '\\') {
    ++i; // skip '\'
    if (i + 3 <= len && data[i] == 'E' && data[i + 1] == 'O' && data[i + 2] == 'T') {
      break;
    }
    if (i + 6 > len) {
      break;
    }
    engine::netadr_t adr{};
    adr.type = engine::netadr_type::ip;
    adr.ip[0] = data[i + 0];
    adr.ip[1] = data[i + 1];
    adr.ip[2] = data[i + 2];
    adr.ip[3] = data[i + 3];
    // Port is already big-endian on the wire, matching engine::netadr_t::port!
    std::memcpy(&adr.port, data + i + 4, 2);
    if ((adr.ip[0] | adr.ip[1] | adr.ip[2] | adr.ip[3]) != 0 && adr.port != 0) {
      out.push_back(adr);
    }
    i += 6;
  }
  return out;
}

std::vector<uint8_t> build_getservers_response(const std::vector<engine::netadr_t> &servers) {
  std::vector<uint8_t> out;
  out.reserve(servers.size() * 7 + 4);
  for (const auto &adr : servers) {
    out.push_back('\\');
    out.push_back(adr.ip[0]);
    out.push_back(adr.ip[1]);
    out.push_back(adr.ip[2]);
    out.push_back(adr.ip[3]);
    uint8_t p[2];
    std::memcpy(p, &adr.port, 2);
    out.push_back(p[0]);
    out.push_back(p[1]);
  }
  out.push_back('\\');
  out.push_back('E');
  out.push_back('O');
  out.push_back('T');
  return out;
}

bool set_master(const std::string_view address) {
  engine::netadr_t parsed{};
  if (!network::parse_address(address, parsed, 20810)) {
    return false;
  }
  std::lock_guard lock(list_mutex);
  master_adr = parsed;
  has_master = true;
  return true;
}

bool get_master(engine::netadr_t &out) {
  std::lock_guard lock(list_mutex);
  if (!has_master) {
    return false;
  }
  out = master_adr;
  return true;
}

std::string master_address_string() {
  std::lock_guard lock(list_mutex);
  return has_master ? network::format_address(master_adr) : "";
}

std::vector<std::string> load_favorites() {
  std::vector<std::string> favs;
  std::ifstream in(favorites_path());
  std::string line;
  while (std::getline(in, line)) {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) {
      line.erase(line.begin());
    }
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
      line.pop_back();
    }
    if (!line.empty() && line.front() != '#') {
      favs.push_back(line);
    }
  }
  return favs;
}

bool add_favorite(const std::string_view address) {
  engine::netadr_t adr{};
  if (!network::parse_address(address, adr)) {
    return false;
  }
  const std::string formatted = network::format_address(adr);
  auto favs = load_favorites();
  if (std::find(favs.begin(), favs.end(), formatted) == favs.end()) {
    favs.push_back(formatted);
    std::lock_guard lock(list_mutex);
    save_favorites_locked(favs);
  }
  upsert_target(adr, true);
  return true;
}

bool remove_favorite(const std::string_view address) {
  engine::netadr_t adr{};
  const std::string target = network::parse_address(address, adr) ? network::format_address(adr) : std::string(address);
  auto favs = load_favorites();
  const auto prev_size = favs.size();
  favs.erase(std::remove(favs.begin(), favs.end(), target), favs.end());
  std::lock_guard lock(list_mutex);
  if (favs.size() != prev_size) {
    save_favorites_locked(favs);
  }
  const auto it = entries.find(target);
  if (it != entries.end()) {
    it->second.favorite = false;
    return true;
  }
  return favs.size() != prev_size;
}

void clear() {
  std::lock_guard lock(list_mutex);
  entries.clear();
}

bool upsert_target(const engine::netadr_t &adr, const bool favorite) {
  const std::string key = network::format_address(adr);
  if (key == "(invalid)") {
    return false;
  }
  std::lock_guard lock(list_mutex);
  auto &entry = entries[key];
  entry.address = adr;
  entry.address_str = key;
  if (favorite) {
    entry.favorite = true;
  }
  probe_server(entry);
  return true;
}

void handle_info_response(const engine::netadr_t &from, const std::string_view info_string) {
  const auto fields = network::parse_info_string(info_string);
  const std::string key = network::format_address(from);
  const auto now = std::chrono::steady_clock::now();

  std::lock_guard lock(list_mutex);
  auto &entry = entries[key];
  entry.address = from;
  entry.address_str = key;
  if (auto it = fields.find("hostname"); it != fields.end()) {
    entry.hostname = it->second;
  }
  if (auto it = fields.find("mapname"); it != fields.end()) {
    entry.mapname = it->second;
  }
  if (auto it = fields.find("gametype"); it != fields.end()) {
    entry.gametype = it->second;
  }
  if (auto it = fields.find("mode"); it != fields.end()) {
    entry.mode = it->second;
  }
  entry.clients = parse_int_or(fields, "clients", entry.clients);
  entry.max_clients = parse_int_or(fields, "sv_maxclients", entry.max_clients);
  entry.password_protected = parse_int_or(fields, "pswrd", 0) != 0;
  if (entry.ping_sent.time_since_epoch().count() != 0) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - entry.ping_sent).count();
    entry.ping_ms = static_cast<int>(std::clamp<long long>(ms, 0, 9999));
  } else {
    entry.ping_ms = 0;
  }
  entry.responded = true;
}

void handle_getservers_response(const uint8_t *data, const size_t len) {
  const auto servers = parse_getservers_response(data, len);
  for (const auto &adr : servers) {
    upsert_target(adr, false);
  }
  logging::write("[servers] received %zu server(s) from master", servers.size());
}

void refresh() {
  for (const std::string &fav : load_favorites()) {
    engine::netadr_t adr{};
    if (network::parse_address(fav, adr)) {
      upsert_target(adr, true);
    }
  }

  engine::netadr_t master{};
  if (get_master(master) && loader::unpacked()) {
    const char *tag = game::identify().which == game::mode::singleplayer ? "T5SP" : "T5MP";
    network::send(master, "getservers", std::string(tag) + " full empty");
    logging::write("[servers] queried master %s (%s)", network::format_address(master).c_str(), tag);
  }

  std::lock_guard lock(list_mutex);
  for (auto &[_, entry] : entries) {
    probe_server(entry);
  }
  logging::write("[servers] refreshing %zu known server(s)", entries.size());
}

std::vector<server_entry> snapshot(const std::string_view filter) {
  std::vector<server_entry> out;
  {
    std::lock_guard lock(list_mutex);
    out.reserve(entries.size());
    for (const auto &[_, e] : entries) {
      if (filter.empty() || contains_ci(e.hostname, filter) || contains_ci(e.mapname, filter) ||
          contains_ci(e.gametype, filter) || contains_ci(e.address_str, filter)) {
        out.push_back(e);
      }
    }
  }
  std::sort(out.begin(), out.end(), [](const server_entry &a, const server_entry &b) {
    if (a.responded != b.responded) {
      return a.responded > b.responded;
    }
    if (a.ping_ms != b.ping_ms) {
      return (a.ping_ms < 0 ? 99999 : a.ping_ms) < (b.ping_ms < 0 ? 99999 : b.ping_ms);
    }
    return a.address_str < b.address_str;
  });
  return out;
}

bool join_index(const size_t one_based_index) {
  const auto list = snapshot();
  if (one_based_index == 0 || one_based_index > list.size()) {
    return false;
  }
  return network::connect_to(list[one_based_index - 1].address_str);
}

void open_browser_window() {
  if (GetEnvironmentVariableW(L"BO1_CLIENT_SELFTEST", nullptr, 0) != 0 ||
      GetEnvironmentVariableW(L"BO1_CLIENT_NOCONSOLE", nullptr, 0) != 0) {
    return;
  }
  if (browser_open.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  std::thread(run_browser_window).detach();
}

REGISTER_COMPONENT(component)
} // namespace server_list
