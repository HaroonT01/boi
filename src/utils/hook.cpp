#include "hook.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <unordered_map>

namespace hook {
namespace {
std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string import_key(const std::string_view library, const std::string_view function) {
  return to_lower(library) + "!" + std::string(function);
}

std::unordered_map<std::string, void *> &originals() {
  static std::unordered_map<std::string, void *> map;
  return map;
}
} // namespace

int patch_imports(const import_resolver resolver) {
  const auto base = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
  if (!base) {
    return 0;
  }
  const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
    return 0;
  }
  const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) {
    return 0;
  }
  const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) {
    return 0;
  }

  int patched = 0;
  const auto *desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
  for (; desc->Name != 0; ++desc) {
    const char *dll_name = reinterpret_cast<const char *>(base + desc->Name);
    const DWORD lookup_rva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
    const auto *lookup = reinterpret_cast<const IMAGE_THUNK_DATA32 *>(base + lookup_rva);
    auto *thunk = reinterpret_cast<IMAGE_THUNK_DATA32 *>(base + desc->FirstThunk);

    for (; lookup->u1.AddressOfData != 0; ++lookup, ++thunk) {
      std::string func_name;
      if (IMAGE_SNAP_BY_ORDINAL32(lookup->u1.Ordinal)) {
        func_name = "#" + std::to_string(IMAGE_ORDINAL32(lookup->u1.Ordinal));
      } else {
        const auto *by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + lookup->u1.AddressOfData);
        func_name = reinterpret_cast<const char *>(by_name->Name);
      }

      void *replacement = resolver(dll_name, func_name);
      if (!replacement) {
        continue;
      }

      void *current = reinterpret_cast<void *>(static_cast<uintptr_t>(thunk->u1.Function));
      originals()[import_key(dll_name, func_name)] = current;

      DWORD old_protect = 0;
      if (VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), PAGE_READWRITE, &old_protect)) {
        thunk->u1.Function = static_cast<DWORD>(reinterpret_cast<uintptr_t>(replacement));
        VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), old_protect, &old_protect);
        ++patched;
      }
    }
  }
  return patched;
}

void *original_import(const std::string_view library, const std::string_view function) {
  const auto &map = originals();
  const auto it = map.find(import_key(library, function));
  return it != map.end() ? it->second : nullptr;
}

bool write_bytes(const uintptr_t address, const void *data, const size_t size) {
  auto *dest = reinterpret_cast<void *>(address);
  DWORD old_protect = 0;
  if (!VirtualProtect(dest, size, PAGE_EXECUTE_READWRITE, &old_protect)) {
    return false;
  }
  std::memcpy(dest, data, size);
  VirtualProtect(dest, size, old_protect, &old_protect);
  FlushInstructionCache(GetCurrentProcess(), dest, size);
  return true;
}

bool nop(const uintptr_t address, const size_t size) {
  auto *dest = reinterpret_cast<void *>(address);
  DWORD old_protect = 0;
  if (!VirtualProtect(dest, size, PAGE_EXECUTE_READWRITE, &old_protect)) {
    return false;
  }
  std::memset(dest, 0x90, size);
  VirtualProtect(dest, size, old_protect, &old_protect);
  FlushInstructionCache(GetCurrentProcess(), dest, size);
  return true;
}

bool call(const uintptr_t address, void *target, uintptr_t *original_target) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(address);
  if (original_target && bytes[0] == 0xE8) {
    int32_t old_rel = 0;
    std::memcpy(&old_rel, bytes + 1, sizeof(old_rel));
    *original_target = address + 5 + static_cast<uintptr_t>(static_cast<intptr_t>(old_rel));
  }
  uint8_t patch[5];
  patch[0] = 0xE8;
  const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (address + 5));
  std::memcpy(patch + 1, &rel, sizeof(rel));
  return write_bytes(address, patch, sizeof(patch));
}

bool jump(const uintptr_t address, void *target) {
  uint8_t patch[5];
  patch[0] = 0xE9;
  const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(target) - (address + 5));
  std::memcpy(patch + 1, &rel, sizeof(rel));
  return write_bytes(address, patch, sizeof(patch));
}
} // namespace hook
