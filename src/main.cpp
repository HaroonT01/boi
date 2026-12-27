// Loaded by BO1 via standalone launcher (bo1-client.exe) or drop-in XINPUT1_3.dll.
// Controller calls forward to the system's XInput DLL while BOIII-style components
// handle IAT hooks, scheduling, store interfaces, Demonware, GSC, networking, and social.
#include "component/scheduler.hpp"
#include "engine.hpp"
#include "game.hpp"
#include "loader/component_loader.hpp"
#include "log.hpp"
#include "ownership.hpp"
#include "selftest.hpp"

#include <windows.h>
#include <xinput.h>

#include <mutex>
#include <string>

namespace {
struct {
  DWORD(WINAPI *get_state)(DWORD, XINPUT_STATE *);
  DWORD(WINAPI *set_state)(DWORD, XINPUT_VIBRATION *);
  DWORD(WINAPI *get_capabilities)(DWORD, DWORD, XINPUT_CAPABILITIES *);
  void(WINAPI *enable)(BOOL);
} real;

template <typename T>
void find_proc(const HMODULE module, T &function, const char *name) {
  function = reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(module, name)));
}

void on_controller_poll() {
  if (game::identify().which == game::mode::unknown || !engine::find().complete()) {
    return;
  }
  if (!loader::unpacked()) {
    loader::post_unpack();
  }
  scheduler::execute(scheduler::pipeline::main);
}

void load_real() {
  static std::once_flag once;
  std::call_once(once, [] {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    for (const wchar_t *name : {L"xinput1_3.dll", L"xinput1_4.dll", L"xinput9_1_0.dll"}) {
      const std::wstring path = std::wstring{system} + L"\\" + name;
      if (const HMODULE module = LoadLibraryW(path.c_str())) {
        find_proc(module, real.get_state, "XInputGetState");
        find_proc(module, real.set_state, "XInputSetState");
        find_proc(module, real.get_capabilities, "XInputGetCapabilities");
        find_proc(module, real.enable, "XInputEnable");
        logging::write("[input] using the system's %ls", name);
        return;
      }
    }
    logging::write("[input] no XInput found: controllers will not work");
  });
}
} // namespace

extern "C" {
DWORD WINAPI proxy_GetState(DWORD user, XINPUT_STATE *state) {
  load_real();
  on_controller_poll();
  return real.get_state ? real.get_state(user, state) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI proxy_SetState(DWORD user, XINPUT_VIBRATION *vibration) {
  load_real();
  return real.set_state ? real.set_state(user, vibration) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI proxy_GetCapabilities(DWORD user, DWORD flags, XINPUT_CAPABILITIES *capabilities) {
  load_real();
  return real.get_capabilities ? real.get_capabilities(user, flags, capabilities) : ERROR_DEVICE_NOT_CONNECTED;
}

void WINAPI proxy_Enable(BOOL enable) {
  load_real();
  if (real.enable) {
    real.enable(enable);
  }
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
    logging::open();
    const game::build &build = game::identify();
    logging::write("[client] bo1-client 0.1");
    logging::write("[client] running in: %s (timestamp %#x, size %#x)", build.name,
                   static_cast<unsigned>(build.timestamp), static_cast<unsigned>(build.size_of_image));
    if (build.which == game::mode::unknown) {
      logging::write("[client] not a known build: changing nothing");
    } else {
      const engine::parts &parts = engine::find();
      logging::write("[engine] %s (com_frame=%#x, sys_print=%#x, gsc=%s/%zu, net=%s, ded=%s)",
                     parts.complete() ? "all parts found" : "code not unpacked yet (will rescan in post_unpack)",
                     static_cast<unsigned>(parts.com_frame_call),
                     static_cast<unsigned>(reinterpret_cast<uintptr_t>(parts.sys_print)),
                     parts.gsc_complete() ? "ready" : "missing", parts.rawfile_asset_calls.size(),
                     parts.network_complete() ? "ready" : "missing",
                     parts.dedicated_complete() ? "ready" : "n/a");
    }
    if (ownership::check() == ownership::result::not_checked) {
      logging::write("[client] ownership: placeholder, not checked");
    }
    if (build.which != game::mode::unknown) {
      loader::post_start();
      loader::install_imports();
      loader::post_load();
      selftest::run_if_asked();
    }
  } else if (reason == DLL_PROCESS_DETACH) {
    if (game::identify().which != game::mode::unknown) {
      loader::pre_destroy();
    }
  }
  return TRUE;
}
