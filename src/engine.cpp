#include "engine.hpp"

#include <windows.h>

#include <cstddef>
#include <cstring>
#include <string_view>
#include <vector>

namespace engine {
namespace {
struct range {
  const uint8_t *begin{};
  const uint8_t *end{};

  bool contains(const uintptr_t address) const {
    return address >= reinterpret_cast<uintptr_t>(begin) && address < reinterpret_cast<uintptr_t>(end);
  }
};

range section(const char *name) {
  const auto base = reinterpret_cast<const uint8_t *>(GetModuleHandleW(nullptr));
  const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
  const IMAGE_SECTION_HEADER *header = IMAGE_FIRST_SECTION(nt);
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++header) {
    if (std::strncmp(reinterpret_cast<const char *>(header->Name), name, IMAGE_SIZEOF_SHORT_NAME) == 0) {
      const uint8_t *begin = base + header->VirtualAddress;
      return {begin, begin + header->Misc.VirtualSize};
    }
  }
  return {};
}

uint32_t read(const uint8_t *at) {
  uint32_t value;
  std::memcpy(&value, at, sizeof(value));
  return value;
}

template <typename F>
void each_text(const range &data, const std::string_view text, F &&visit) {
  for (const uint8_t *at = data.begin + 1; at + text.size() < data.end; ++at) {
    if (*at == static_cast<uint8_t>(text[0]) && at[-1] == 0 && at[text.size()] == 0 &&
        std::memcmp(at, text.data(), text.size()) == 0) {
      visit(reinterpret_cast<uintptr_t>(at));
    }
  }
}

uintptr_t called_with(const range &code, const range &data, const std::string_view text) {
  uintptr_t result = 0;
  each_text(data, text, [&](const uintptr_t address) {
    for (const uint8_t *at = code.begin; at + 32 < code.end && !result; ++at) {
      if (*at != 0x68 || read(at + 1) != address) {
        continue;
      }
      const uint8_t *next = at + 5;
      if (*next == 0xA3) {
        next += 5;
      }
      if (*next == 0xE8) {
        const uintptr_t target = reinterpret_cast<uintptr_t>(next) + 5 + read(next + 1);
        if (code.contains(target)) {
          result = target;
        }
      }
    }
  });
  return result;
}

const uint8_t *find_bytes(const range &code, const std::string_view pattern) {
  std::vector<int> bytes;
  for (size_t i = 0; i + 1 < pattern.size(); i += 3) {
    const auto digit = [](const char c) { return c <= '9' ? c - '0' : c - 'A' + 10; };
    bytes.push_back(pattern[i] == '?' ? -1 : digit(pattern[i]) * 16 + digit(pattern[i + 1]));
  }
  const uint8_t *found = nullptr;
  for (const uint8_t *at = code.begin; at + bytes.size() <= code.end; ++at) {
    size_t i = 0;
    while (i < bytes.size() && (bytes[i] < 0 || at[i] == bytes[i])) {
      ++i;
    }
    if (i == bytes.size()) {
      if (found) {
        return nullptr;
      }
      found = at;
    }
  }
  return found;
}

template <typename T>
void set(T &target, const uintptr_t address) {
  target = reinterpret_cast<T>(address);
}

parts scan_now() {
  parts found{};
  const range code = section(".text");
  const range data = section(".rdata");
  if (!code.begin || !data.begin) {
    return found;
  }

  set(found.register_bool, called_with(code, data, "aim_autoaim_enabled"));
  set(found.register_int, called_with(code, data, "com_maxfps"));
  set(found.register_float, called_with(code, data, "cg_fov"));

  // Dvar_RegisterNew: imul esi, esi, 0x70; add esi, s_dvarPool; mov [s_dvars + eax*4], esi; inc eax; mov [s_dvarCount], eax
  if (const uint8_t *at = find_bytes(code, "6B F6 70 81 C6 ?? ?? ?? ?? 89 34 85 ?? ?? ?? ?? 40 A3 ?? ?? ?? ??")) {
    set(found.settings, read(at + 12));
    set(found.setting_count, read(at + 18));
  }

  // Cmd_AddCommandInternal
  if (const uint8_t *at = find_bytes(code, "56 8B 74 24 08 56 E8 ?? ?? ?? ?? 83 C4 04 85 C0 74 19 83 7C 24 0C 00 74 31")) {
    set(found.add_command, reinterpret_cast<uintptr_t>(at));
    for (const uint8_t *scan = at + 0x20; scan + 16 < code.end && scan < at + 0x55; ++scan) {
      if (scan[0] == 0x8B && scan[1] == 0x15 && scan[6] == 0x89 && scan[7] == 0x10 && scan[8] == 0xC6 &&
          scan[9] == 0x40 && scan[10] == 0x14 && scan[11] == 0x00 && scan[12] == 0xA3) {
        set(found.commands, read(scan + 2));
        break;
      }
    }
  }

  // Cmd_ExecuteSingleCommand(int localClientNum, int controllerIndex, const char *text)
  if (const uint8_t *at = find_bytes(
          code, "8B 44 24 0C 8B 4C 24 08 8B 54 24 04 6A 00 50 6A 00 51 52 E8 ?? ?? ?? ?? 83 C4 14 C3")) {
    set(found.run_command, reinterpret_cast<uintptr_t>(at));
  }

  // Cbuf_AddText(int localClientNum, const char *text)
  if (const uint8_t *at = find_bytes(code, "6A 35 E8 ?? ?? ?? ?? 8B 4C 24 0C 83 C4 04 8B D1 85 C9 74 1F 8A 01 3C 70")) {
    set(found.cbuf_add_text, reinterpret_cast<uintptr_t>(at));
  }

  // Sys_GetValue(int which)
  if (const uint8_t *at = find_bytes(code, "A1 ?? ?? ?? ?? 64 8B 0D 2C 00 00 00 8B 14 81 8B 82 ?? ?? ?? ?? 8B 4C 24 "
                                           "04 8B 04 88 C3")) {
    set(found.thread_value, reinterpret_cast<uintptr_t>(at));
    set(found.tls_index, read(at + 1));
    found.thread_values_offset = read(at + 17);
  }

  // g_mainThreadId via Cmd_TokenizeStringWithLimit -> Sys_IsMainThread (+0x33: cmp ecx, [g_mainThreadId])
  if (const uint8_t *at = find_bytes(code, "B8 00 02 00 00 2B 86 E4 28 00 00")) {
    if (at + 0x25 < code.end && at[0x1E] == 0xE8) {
      const uintptr_t site = reinterpret_cast<uintptr_t>(at + 0x1E);
      const uintptr_t fn = site + 5 + read(at + 0x1F);
      if (code.contains(fn) && fn + 0x39 < reinterpret_cast<uintptr_t>(code.end)) {
        const auto *fbytes = reinterpret_cast<const uint8_t *>(fn);
        if (fbytes[0x33] == 0x3B && fbytes[0x34] == 0x0D) {
          set(found.main_thread_id, read(fbytes + 0x35));
        }
      }
    }
  }

  // WinMain loop: push 5; call Sleep; ... test al, al; je loop; call Com_Frame; jmp loop
  if (const uint8_t *at = find_bytes(code, "6A 05 FF D6")) {
    for (const uint8_t *scan = at + 4; scan + 12 < code.end && scan < at + 0x38; ++scan) {
      if (scan[0] == 0x84 && scan[1] == 0xC0 && scan[2] == 0x74 && scan[4] == 0xE8 && scan[9] == 0xEB) {
        const uintptr_t site = reinterpret_cast<uintptr_t>(scan + 4);
        const uintptr_t target = site + 5 + read(scan + 5);
        if (code.contains(target)) {
          found.com_frame_call = site;
          set(found.com_frame, target);
          break;
        }
      }
    }
  }

  // Sys_Print(const char *msg)
  if (const uint8_t *at = find_bytes(
          code, "83 3D ?? ?? ?? ?? 00 56 8B 74 24 08 74 07 56 FF 15 ?? ?? ?? ?? 56 E8 ?? ?? ?? ?? 83 C4 04 5E C3")) {
    set(found.sys_print, reinterpret_cast<uintptr_t>(at));
    found.sys_print_conbuf_call = reinterpret_cast<uintptr_t>(at + 22);
  }

  // DB_FindXAssetHeader via Scr_ReadFile_FastFile (push -1; push 1; push ebp; push 0x24; call DB_FindXAssetHeader)
  if (const uint8_t *at = find_bytes(code, "6A FF 6A 01 55 6A 24 E8")) {
    const uintptr_t site = reinterpret_cast<uintptr_t>(at + 7);
    const uintptr_t target = site + 5 + read(at + 8);
    if (code.contains(target)) {
      set(found.db_find_xasset_header, target);
    }
  }
  if (found.db_find_xasset_header) {
    const uintptr_t db_target = reinterpret_cast<uintptr_t>(found.db_find_xasset_header);
    for (const uint8_t *at = code.begin + 2; at + 5 <= code.end; ++at) {
      if (at[0] == 0xE8 && at[-2] == 0x6A && at[-1] == static_cast<uint8_t>(asset_type_rawfile)) {
        const uintptr_t site = reinterpret_cast<uintptr_t>(at);
        if (site + 5 + read(at + 1) == db_target) {
          found.rawfile_asset_calls.push_back(site);
        }
      }
    }
  }

  // Scr_LoadScript(int inst, const char *filename)
  if (const uint8_t *at = find_bytes(
          code, "B8 00 38 00 00 E8 ?? ?? ?? ?? 8B 8C 24 08 38 00 00 8B 94 24 04 38 00 00 6A 00 6A 00 8D 44 24 08 50 51 52 E8")) {
    set(found.scr_load_script, reinterpret_cast<uintptr_t>(at));
  }

  // Scr_GetFunctionHandle(int inst, const char *file, const char *func) + g_codeCallback_StartGameType
  uintptr_t start_gametype_handle = 0;
  each_text(data, "CodeCallback_StartGameType", [&](const uintptr_t str_addr) {
    for (const uint8_t *at = code.begin; at + 80 < code.end && !found.scr_get_function_handle; ++at) {
      if (*at != 0x68 || read(at + 1) != str_addr) {
        continue;
      }
      for (const uint8_t *scan = at + 5; scan + 5 < at + 20; ++scan) {
        if (*scan == 0xE8) {
          const uintptr_t target = reinterpret_cast<uintptr_t>(scan) + 5 + read(scan + 1);
          if (code.contains(target)) {
            set(found.scr_get_function_handle, target);
            break;
          }
        }
      }
      for (const uint8_t *scan = at + 5; scan + 6 < at + 80 && !start_gametype_handle; ++scan) {
        if (scan[0] == 0x89 && (scan[1] == 0x35 || scan[1] == 0x3D)) {
          start_gametype_handle = read(scan + 2);
        }
      }
    }
  });

  // Scr_ExecThread(int inst, int handle, unsigned int param_count)
  if (const uint8_t *at = find_bytes(code, "53 55 56 8B 74 24 10 57 8B FE 6B FF 58 8B 9F ?? ?? ?? ?? 03 5C 24 18")) {
    set(found.scr_exec_thread, reinterpret_cast<uintptr_t>(at));
  }

  // Scr_FreeThread(uint16_t thread_id, int inst)
  if (const uint8_t *at = find_bytes(code, "0F B7 44 24 04 8B 4C 24 08 50 51 E8 ?? ?? ?? ?? 83 C4 08 C3")) {
    set(found.scr_free_thread, reinterpret_cast<uintptr_t>(at));
  }

  // Scr_StartGameType exec call site (MP)
  if (start_gametype_handle) {
    for (const uint8_t *at = code.begin; at + 30 <= code.end; ++at) {
      if (at[0] == 0xA1 && read(at + 1) == start_gametype_handle && at[5] == 0x6A && at[6] == 0x00 &&
          at[7] == 0x50 && at[8] == 0x6A && at[9] == 0x00 && at[10] == 0xE8 && at[15] == 0x0F && at[16] == 0xB7 &&
          at[17] == 0xC0) {
        found.scr_start_gametype_exec_call = reinterpret_cast<uintptr_t>(at + 10);
        break;
      }
    }
  }

  // NET_StringToAdr(const char *s, netadr_t *a)
  if (const uint8_t *at =
          find_bytes(code, "81 EC 00 04 00 00 56 8B B4 24 08 04 00 00 B9 ?? ?? ?? ?? 8B C6 8A 10 3A 11")) {
    set(found.net_string_to_adr, reinterpret_cast<uintptr_t>(at));
  }

  // CL_Connect_f: in MP locate via "usage: connect ip.ip.ip.ip:port\n", else unique CmdArgs(2) pattern (SP)
  {
    static constexpr std::string_view usage_str = "usage: connect ip.ip.ip.ip:port\n";
    for (const uint8_t *s = data.begin; s + usage_str.size() < data.end && !found.cl_connect_f; ++s) {
      if (*s == 'u' && s[usage_str.size()] == 0 && std::memcmp(s, usage_str.data(), usage_str.size()) == 0) {
        const uintptr_t str_addr = reinterpret_cast<uintptr_t>(s);
        for (const uint8_t *at = code.begin + 0x28; at + 5 < code.end && !found.cl_connect_f; ++at) {
          if (*at == 0x68 && read(at + 1) == str_addr) {
            for (const uint8_t *back = at; back >= at - 0x28; --back) {
              if (back[0] == 0x83 && back[1] == 0xEC && back[2] == 0x10 && back[3] == 0x6A && back[4] == 0x04) {
                set(found.cl_connect_f, reinterpret_cast<uintptr_t>(back));
                break;
              }
            }
          }
        }
      }
    }
  }
  if (!found.cl_connect_f) {
    if (const uint8_t *at = find_bytes(code, "83 EC 10 6A 04 E8 ?? ?? ?? ?? 8B 08 83 C4 04 83 BC 88 84 00 00 00 02")) {
      set(found.cl_connect_f, reinterpret_cast<uintptr_t>(at));
    }
  }

  // NET_OutOfBandPrint(int sock, netadr_t adr, const char *data)
  if (const uint8_t *at = find_bytes(
          code, "B0 FF A2 ?? ?? ?? ?? A2 ?? ?? ?? ?? A2 ?? ?? ?? ?? A2 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 40 18")) {
    set(found.net_out_of_band_print, reinterpret_cast<uintptr_t>(at));
  }

  // CL_ConnectionlessPacket (eax=localClientNum, stack: netadr_t from, msg_t *msg, int time)
  if (const uint8_t *at =
          find_bytes(code, "81 EC 44 ?? 00 00 53 55 8B AC 24 60 ?? 00 00 56 57 6A 04 8B F0 E8")) {
    const uintptr_t fn_addr = reinterpret_cast<uintptr_t>(at);
    found.cl_connectionless_packet = fn_addr;
    for (const uint8_t *scan = code.begin; scan + 5 <= code.end; ++scan) {
      if (*scan == 0xE8) {
        const uintptr_t site = reinterpret_cast<uintptr_t>(scan);
        if (site + 5 + read(scan + 1) == fn_addr) {
          found.cl_oob_calls.push_back(site);
        }
      }
    }
  }

  // SVC_ConnectionlessPacket(netadr_t from, msg_t *msg)
  if (const uint8_t *at =
          find_bytes(code, "81 EC 00 04 00 00 53 8B 9C 24 18 04 00 00 55 56 57 53 83 CD FF E8")) {
    const uintptr_t fn_addr = reinterpret_cast<uintptr_t>(at);
    set(found.svc_connectionless_packet, fn_addr);
    for (const uint8_t *scan = code.begin; scan + 5 <= code.end; ++scan) {
      if (*scan == 0xE8) {
        const uintptr_t site = reinterpret_cast<uintptr_t>(scan);
        if (site + 5 + read(scan + 1) == fn_addr) {
          found.svc_oob_calls.push_back(site);
        }
      }
    }
  }

  // com_dedicated dvar pointer (MP: push "dedicated"; ... call Dvar_RegisterEnum; add esp, 0x34; mov [com_dedicated], eax; cmp dword ptr [eax+0x18], 0)
  each_text(data, "dedicated", [&](const uintptr_t str_addr) {
    for (const uint8_t *at = code.begin; at + 40 < code.end && !found.com_dedicated; ++at) {
      if (*at != 0x68 || read(at + 1) != str_addr) {
        continue;
      }
      for (const uint8_t *scan = at + 5; scan + 9 < at + 32; ++scan) {
        if (scan[0] == 0xA3 && scan[5] == 0x83 && scan[6] == 0x78 && scan[7] == 0x18 && scan[8] == 0x00) {
          set(found.com_dedicated, read(scan + 1));
          break;
        }
      }
    }
  });

  return found;
}

parts cached_parts{};
bool scanned_once = false;
} // namespace

bool parts::complete() const {
  return register_bool && register_int && register_float && settings && add_command && run_command && thread_value;
}

bool parts::gsc_complete() const {
  return db_find_xasset_header && !rawfile_asset_calls.empty() && scr_load_script && scr_get_function_handle &&
         scr_exec_thread && scr_free_thread;
}

bool parts::network_complete() const {
  return cl_connect_f && net_string_to_adr && net_out_of_band_print && cl_connectionless_packet &&
         !cl_oob_calls.empty() && svc_connectionless_packet && !svc_oob_calls.empty();
}

bool parts::dedicated_complete() const { return com_dedicated != nullptr; }

const parts &find() {
  if (!scanned_once || !cached_parts.complete()) {
    cached_parts = scan_now();
    scanned_once = true;
  }
  return cached_parts;
}

const parts &rescan() {
  cached_parts = scan_now();
  scanned_once = true;
  return cached_parts;
}
} // namespace engine
