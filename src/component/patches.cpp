#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"

#include <windows.h>

#include <cctype>
#include <string_view>

namespace patches {
namespace {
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

void WINAPI hook_ExitProcess(const UINT code) {
  logging::write("[patches] ExitProcess(%u) called from %p", code, __builtin_return_address(0));
  loader::pre_destroy();
  using fn = void(WINAPI *)(UINT);
  if (const auto orig = reinterpret_cast<fn>(hook::original_import("kernel32.dll", "ExitProcess"))) {
    orig(code);
  }
  ExitProcess(code);
}

BOOL WINAPI hook_TerminateProcess(const HANDLE process, const UINT code) {
  logging::write("[patches] TerminateProcess(%p, %u) called from %p", process, code, __builtin_return_address(0));
  using fn = BOOL(WINAPI *)(HANDLE, UINT);
  if (const auto orig = reinterpret_cast<fn>(hook::original_import("kernel32.dll", "TerminateProcess"))) {
    return orig(process, code);
  }
  return TerminateProcess(process, code);
}

int WINAPI hook_MessageBoxA(const HWND hwnd, const LPCSTR text, const LPCSTR caption, const UINT type) {
  logging::write("[patches] MessageBoxA from %p: [%s] %s", __builtin_return_address(0),
                 caption ? caption : "(null)", text ? text : "(null)");
  // Avoid blocking headless/dedicated runs on modal dialogs.
  if (GetEnvironmentVariableW(L"BO1_CLIENT_AUTOCMD", nullptr, 0) != 0 ||
      GetEnvironmentVariableW(L"BO1_CLIENT_DEDICATED", nullptr, 0) != 0) {
    return IDOK;
  }
  using fn = int(WINAPI *)(HWND, LPCSTR, LPCSTR, UINT);
  if (const auto orig = reinterpret_cast<fn>(hook::original_import("user32.dll", "MessageBoxA"))) {
    return orig(hwnd, text, caption, type);
  }
  return IDOK;
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void *load_import(const std::string_view library, const std::string_view function) override {
    if (equals_ci(library, "kernel32.dll")) {
      if (function == "ExitProcess") {
        return reinterpret_cast<void *>(hook_ExitProcess);
      }
      if (function == "TerminateProcess") {
        return reinterpret_cast<void *>(hook_TerminateProcess);
      }
    } else if (equals_ci(library, "user32.dll")) {
      if (function == "MessageBoxA") {
        return reinterpret_cast<void *>(hook_MessageBoxA);
      }
    }
    return nullptr;
  }
};
} // namespace

REGISTER_COMPONENT(component)
} // namespace patches
