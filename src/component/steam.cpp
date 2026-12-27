#include "steam.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"
#include "friends.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace steam {
namespace {
struct callback_base {
  struct vtable_t {
    void(__attribute__((thiscall)) * run)(callback_base *self, void *param);
    void(__attribute__((thiscall)) * run_call_result)(callback_base *self, void *param, bool io_failure,
                                                      uint64_t call_handle);
    int(__attribute__((thiscall)) * get_size)(callback_base *self);
  };
  const vtable_t *vtable;
  uint8_t flags;
  int callback_id;
};

struct pending_call_result {
  uint64_t handle;
  int callback_id;
  std::vector<uint8_t> data;
};

struct registered_call_result {
  uint64_t handle;
  callback_base *callback;
};

std::mutex callback_mutex;
uint64_t next_call_handle = 1;
std::vector<callback_base *> registered_callbacks;
std::vector<registered_call_result> registered_results;
std::vector<pending_call_result> pending_results;

uint64_t queue_call_result(const int callback_id, const void *data, const size_t size) {
  std::lock_guard lock(callback_mutex);
  const uint64_t handle = next_call_handle++;
  pending_call_result item;
  item.handle = handle;
  item.callback_id = callback_id;
  item.data.resize(size);
  if (size > 0 && data) {
    std::memcpy(item.data.data(), data, size);
  }
  pending_results.push_back(std::move(item));
  return handle;
}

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

int __attribute__((thiscall)) stub_zero(void *) { return 0; }

// ---- ISteamUser ----
struct generic_interface {
  void *const *vtable;
};

int __attribute__((thiscall)) user_get_hsteam_user(void *) { return 1; }
bool __attribute__((thiscall)) user_logged_on(void *) { return true; }
uint64_t *__attribute__((thiscall)) user_get_steam_id(void *, uint64_t *out) {
  *out = user_id();
  return out;
}
int __attribute__((thiscall)) user_initiate_game_connection(void *, void *, int, uint64_t, uint32_t, uint16_t, bool) {
  return 0;
}
void __attribute__((thiscall)) user_terminate_game_connection(void *, uint32_t, uint16_t) {}
uint64_t __attribute__((thiscall)) user_request_encrypted_app_ticket(void *, void *, int) {
  const int result_ok = 1;
  return queue_call_result(154, &result_ok, sizeof(result_ok));
}
bool __attribute__((thiscall)) user_get_encrypted_app_ticket(void *, void *ticket, const int max_ticket,
                                                             uint32_t *out_size) {
  static constexpr char placeholder[] = "BO1CLIENT";
  const uint32_t len = sizeof(placeholder) - 1;
  if (out_size) {
    *out_size = len;
  }
  if (!ticket || max_ticket < static_cast<int>(len)) {
    return false;
  }
  std::memcpy(ticket, placeholder, len);
  return true;
}

void *const user_vtable[24] = {
    reinterpret_cast<void *>(user_get_hsteam_user),
    reinterpret_cast<void *>(user_logged_on),
    reinterpret_cast<void *>(user_get_steam_id),
    reinterpret_cast<void *>(user_initiate_game_connection),
    reinterpret_cast<void *>(user_terminate_game_connection),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(user_request_encrypted_app_ticket),
    reinterpret_cast<void *>(user_get_encrypted_app_ticket),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
};
generic_interface user_instance{user_vtable};

// ---- ISteamFriends ----
const char *__attribute__((thiscall)) friends_get_persona_name(void *) { return player_name(); }
int __attribute__((thiscall)) friends_get_persona_state(void *) { return 1; }
int __attribute__((thiscall)) friends_get_friend_count(void *, const int friend_flags) {
  if ((friend_flags & 0x04) == 0 && friend_flags != -1) {
    return 0;
  }
  return static_cast<int>(friends::count());
}
uint64_t *__attribute__((thiscall)) friends_get_friend_by_index(void *, uint64_t *out, const int index,
                                                                const int friend_flags) {
  *out = 0;
  if (index >= 0 && ((friend_flags & 0x04) != 0 || friend_flags == -1)) {
    friends::friend_entry entry{};
    if (friends::get_by_index(static_cast<size_t>(index), entry)) {
      *out = entry.xuid;
    }
  }
  return out;
}
int __attribute__((thiscall)) friends_get_friend_relationship(void *, const uint64_t friend_id) {
  friends::friend_entry entry{};
  return friends::find_by_xuid(friend_id, entry) ? 3 : 0;
}
int __attribute__((thiscall)) friends_get_friend_persona_state(void *, const uint64_t friend_id) {
  friends::friend_entry entry{};
  if (!friends::find_by_xuid(friend_id, entry)) {
    return 0;
  }
  return entry.state == friends::presence_state::offline ? 0 : 1;
}
const char *__attribute__((thiscall)) friends_get_friend_persona_name(void *, const uint64_t friend_id) {
  static thread_local std::string cached_name;
  friends::friend_entry entry{};
  if (!friends::find_by_xuid(friend_id, entry)) {
    return "";
  }
  cached_name = entry.name;
  return cached_name.c_str();
}
void __attribute__((thiscall)) friends_activate_overlay(void *, const char *) {}
void __attribute__((thiscall)) friends_activate_overlay_to_user(void *, const char *, uint64_t) {}
void __attribute__((thiscall)) friends_activate_overlay_to_webpage(void *, const char *) {}
void __attribute__((thiscall)) friends_activate_overlay_to_store(void *, uint32_t, int) {}

void *const friends_vtable[28] = {
    reinterpret_cast<void *>(friends_get_persona_name),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(friends_get_persona_state),
    reinterpret_cast<void *>(friends_get_friend_count),
    reinterpret_cast<void *>(friends_get_friend_by_index),
    reinterpret_cast<void *>(friends_get_friend_relationship),
    reinterpret_cast<void *>(friends_get_friend_persona_state),
    reinterpret_cast<void *>(friends_get_friend_persona_name),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(friends_activate_overlay),
    reinterpret_cast<void *>(friends_activate_overlay_to_user),
    reinterpret_cast<void *>(friends_activate_overlay_to_webpage),
    reinterpret_cast<void *>(friends_activate_overlay_to_store),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),
};
generic_interface friends_instance{friends_vtable};

// ---- ISteamApps ----
bool __attribute__((thiscall)) apps_bool_true(void *) { return true; }
bool __attribute__((thiscall)) apps_bool_false(void *) { return false; }
const char *__attribute__((thiscall)) apps_language(void *) { return "english"; }
bool __attribute__((thiscall)) apps_bool_true_u32(void *, uint32_t) { return true; }
uint32_t __attribute__((thiscall)) apps_u32_zero_u32(void *, uint32_t) { return 0; }
int __attribute__((thiscall)) apps_int_zero(void *) { return 0; }

void *const apps_vtable[16] = {
    reinterpret_cast<void *>(apps_bool_true),     reinterpret_cast<void *>(apps_bool_false),
    reinterpret_cast<void *>(apps_bool_false),    reinterpret_cast<void *>(apps_bool_false),
    reinterpret_cast<void *>(apps_language),      reinterpret_cast<void *>(apps_language),
    reinterpret_cast<void *>(apps_bool_true_u32), reinterpret_cast<void *>(apps_bool_true_u32),
    reinterpret_cast<void *>(apps_u32_zero_u32),  reinterpret_cast<void *>(apps_bool_false),
    reinterpret_cast<void *>(apps_int_zero),      reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),          reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),          reinterpret_cast<void *>(stub_zero),
};
generic_interface apps_instance{apps_vtable};

// ---- ISteamUtils ----
const char *__attribute__((thiscall)) utils_get_ip_country(void *) { return "US"; }
uint32_t __attribute__((thiscall)) utils_get_app_id(void *) { return app_id(); }
void __attribute__((thiscall)) utils_set_overlay_pos(void *, int) {}

void *const utils_vtable[16] = {
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(utils_get_ip_country),  reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(utils_get_app_id),
    reinterpret_cast<void *>(utils_set_overlay_pos), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
};
generic_interface utils_instance{utils_vtable};

// ---- ISteamUserStats ----
bool __attribute__((thiscall)) stats_request_current(void *) { return true; }
bool __attribute__((thiscall)) stats_get_achievement(void *, const char *, bool *achieved) {
  if (achieved) {
    *achieved = false;
  }
  return true;
}
bool __attribute__((thiscall)) stats_set_achievement(void *, const char *) { return true; }
bool __attribute__((thiscall)) stats_store(void *) { return true; }

void *const user_stats_vtable[16] = {
    reinterpret_cast<void *>(stats_request_current), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stats_get_achievement), reinterpret_cast<void *>(stats_set_achievement),
    reinterpret_cast<void *>(stats_set_achievement), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stats_store),           reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),             reinterpret_cast<void *>(stub_zero),
};
generic_interface user_stats_instance{user_stats_vtable};

// ---- ISteamNetworking, ISteamGameServer, ISteamMasterServerUpdater ----
void __attribute__((thiscall)) gs_void_0(void *) {}
void __attribute__((thiscall)) gs_void_1(void *, uint32_t) {}
void __attribute__((thiscall)) gs_void_2(void *, uint32_t, uint32_t) {}
bool __attribute__((thiscall)) gs_logged_on(void *) { return true; }
uint64_t *__attribute__((thiscall)) gs_get_steam_id(void *, uint64_t *out) {
  *out = user_id();
  return out;
}

void *const zero_vtable[24] = {
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero), reinterpret_cast<void *>(stub_zero),
};
generic_interface networking_instance{zero_vtable};
generic_interface master_server_updater_instance{zero_vtable};

void *const game_server_vtable[36] = {
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_0),       reinterpret_cast<void *>(gs_void_0),
    reinterpret_cast<void *>(gs_logged_on),    reinterpret_cast<void *>(gs_logged_on),
    reinterpret_cast<void *>(gs_get_steam_id), reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_0),
    reinterpret_cast<void *>(gs_void_2),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(gs_void_1),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(stub_zero),       reinterpret_cast<void *>(gs_get_steam_id),
    reinterpret_cast<void *>(gs_void_2),       reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(stub_zero),       reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(gs_void_2),       reinterpret_cast<void *>(gs_void_1),
    reinterpret_cast<void *>(stub_zero),       reinterpret_cast<void *>(stub_zero),
    reinterpret_cast<void *>(gs_void_0),       reinterpret_cast<void *>(stub_zero),
};
generic_interface game_server_instance{game_server_vtable};

bool real_steam_passthrough() { return GetEnvironmentVariableW(L"BO1_CLIENT_REAL_STEAM", nullptr, 0) != 0; }

extern "C" {
bool hook_SteamAPI_RestartAppIfNecessary(const uint32_t requested_app_id) {
  if (real_steam_passthrough()) {
    using fn = bool (*)(uint32_t);
    const auto orig = reinterpret_cast<fn>(hook::original_import("steam_api.dll", "SteamAPI_RestartAppIfNecessary"));
    const bool result = orig ? orig(requested_app_id) : false;
    logging::write("[steam] SteamAPI_RestartAppIfNecessary(%u) -> %s (real)", requested_app_id,
                   result ? "true" : "false");
    if (!result) {
      loader::post_unpack();
    }
    return result;
  }
  logging::write("[steam] SteamAPI_RestartAppIfNecessary(%u) -> false", requested_app_id);
  loader::post_unpack();
  return false;
}

bool hook_SteamAPI_Init() {
  if (real_steam_passthrough()) {
    using fn = bool (*)();
    const auto orig = reinterpret_cast<fn>(hook::original_import("steam_api.dll", "SteamAPI_Init"));
    const bool result = orig ? orig() : false;
    logging::write("[steam] SteamAPI_Init() -> %s (real)", result ? "true" : "false");
    if (result) {
      loader::post_unpack();
    }
    return result;
  }
  logging::write("[steam] SteamAPI_Init() -> true");
  loader::post_unpack();
  return true;
}

void hook_SteamAPI_Shutdown() { logging::write("[steam] SteamAPI_Shutdown()"); }

void hook_SteamAPI_RunCallbacks() {
  std::vector<pending_call_result> results;
  std::vector<registered_call_result> listeners;
  {
    std::lock_guard lock(callback_mutex);
    if (pending_results.empty()) {
      return;
    }
    results.swap(pending_results);
    listeners = registered_results;
  }
  for (auto &res : results) {
    for (const auto &listener : listeners) {
      if (listener.handle == res.handle && listener.callback && listener.callback->vtable) {
        listener.callback->vtable->run_call_result(listener.callback, res.data.data(), false, res.handle);
      }
    }
  }
}

void hook_SteamAPI_RegisterCallback(callback_base *callback, const int id) {
  if (!callback) {
    return;
  }
  callback->callback_id = id;
  std::lock_guard lock(callback_mutex);
  registered_callbacks.push_back(callback);
}

void hook_SteamAPI_UnregisterCallback(callback_base *callback) {
  std::lock_guard lock(callback_mutex);
  registered_callbacks.erase(std::remove(registered_callbacks.begin(), registered_callbacks.end(), callback),
                             registered_callbacks.end());
}

void hook_SteamAPI_RegisterCallResult(callback_base *callback, const uint64_t handle) {
  if (!callback) {
    return;
  }
  std::lock_guard lock(callback_mutex);
  registered_results.push_back({handle, callback});
}

void hook_SteamAPI_UnregisterCallResult(callback_base *callback, const uint64_t handle) {
  std::lock_guard lock(callback_mutex);
  registered_results.erase(std::remove_if(registered_results.begin(), registered_results.end(),
                                          [&](const registered_call_result &entry) {
                                            return entry.callback == callback && entry.handle == handle;
                                          }),
                           registered_results.end());
}

void *hook_SteamUser() { return &user_instance; }
void *hook_SteamFriends() { return &friends_instance; }
void *hook_SteamApps() { return &apps_instance; }
void *hook_SteamUtils() { return &utils_instance; }
void *hook_SteamUserStats() { return &user_stats_instance; }
void *hook_SteamNetworking() { return &networking_instance; }
void *hook_SteamGameServer() { return &game_server_instance; }
void *hook_SteamMasterServerUpdater() { return &master_server_updater_instance; }
bool hook_SteamGameServer_Init(uint32_t, uint16_t, uint16_t, uint16_t, int, const char *) { return true; }
void hook_SteamGameServer_Shutdown() {}
void hook_SteamGameServer_RunCallbacks() {}
} // extern "C"

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::steam; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void *load_import(const std::string_view library, const std::string_view function) override {
    if (!equals_ci(library, "steam_api.dll")) {
      return nullptr;
    }
    if (function == "SteamAPI_RestartAppIfNecessary")
      return reinterpret_cast<void *>(hook_SteamAPI_RestartAppIfNecessary);
    if (function == "SteamAPI_Init")
      return reinterpret_cast<void *>(hook_SteamAPI_Init);
    if (real_steam_passthrough()) {
      return nullptr;
    }
    if (function == "SteamAPI_Shutdown")
      return reinterpret_cast<void *>(hook_SteamAPI_Shutdown);
    if (function == "SteamAPI_RunCallbacks")
      return reinterpret_cast<void *>(hook_SteamAPI_RunCallbacks);
    if (function == "SteamAPI_RegisterCallback")
      return reinterpret_cast<void *>(hook_SteamAPI_RegisterCallback);
    if (function == "SteamAPI_UnregisterCallback")
      return reinterpret_cast<void *>(hook_SteamAPI_UnregisterCallback);
    if (function == "SteamAPI_RegisterCallResult")
      return reinterpret_cast<void *>(hook_SteamAPI_RegisterCallResult);
    if (function == "SteamAPI_UnregisterCallResult")
      return reinterpret_cast<void *>(hook_SteamAPI_UnregisterCallResult);
    if (function == "SteamUser")
      return reinterpret_cast<void *>(hook_SteamUser);
    if (function == "SteamFriends")
      return reinterpret_cast<void *>(hook_SteamFriends);
    if (function == "SteamApps")
      return reinterpret_cast<void *>(hook_SteamApps);
    if (function == "SteamUtils")
      return reinterpret_cast<void *>(hook_SteamUtils);
    if (function == "SteamUserStats")
      return reinterpret_cast<void *>(hook_SteamUserStats);
    if (function == "SteamNetworking")
      return reinterpret_cast<void *>(hook_SteamNetworking);
    if (function == "SteamGameServer")
      return reinterpret_cast<void *>(hook_SteamGameServer);
    if (function == "SteamMasterServerUpdater")
      return reinterpret_cast<void *>(hook_SteamMasterServerUpdater);
    if (function == "SteamGameServer_Init")
      return reinterpret_cast<void *>(hook_SteamGameServer_Init);
    if (function == "SteamGameServer_Shutdown")
      return reinterpret_cast<void *>(hook_SteamGameServer_Shutdown);
    if (function == "SteamGameServer_RunCallbacks")
      return reinterpret_cast<void *>(hook_SteamGameServer_RunCallbacks);
    return nullptr;
  }
};
} // namespace

uint64_t user_id() { return 0x0110000100001337ULL; }

const char *player_name() {
  static const std::string name = [] {
    char buf[64]{};
    const DWORD len = GetEnvironmentVariableA("USERNAME", buf, sizeof(buf));
    if (len > 0 && len < sizeof(buf)) {
      return std::string(buf, len);
    }
    return std::string("Unknown Soldier");
  }();
  return name.c_str();
}

uint32_t app_id() { return game::identify().which == game::mode::singleplayer ? 42700U : 42710U; }

void *friends_interface_ptr() { return &friends_instance; }

REGISTER_COMPONENT(component)
} // namespace steam
