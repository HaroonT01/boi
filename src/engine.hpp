#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine {
// Layouts verified directly from BlackOps.exe (SP/ZM) and BlackOpsMP.exe (MP) (32-bit).
constexpr int asset_type_rawfile = 36; // 0x24 in BO1

struct raw_file {
  const char *name;
  int len;
  const char *buffer;
};
static_assert(offsetof(raw_file, buffer) == 0x08);
static_assert(sizeof(raw_file) == 0x0C);

enum class netadr_type : int32_t {
  bot = 0,
  bad = 1,
  loopback = 2,
  broadcast = 3,
  ip = 4,
};

constexpr int netsrc_client1 = 0;
constexpr int netsrc_server = 1;
constexpr uint16_t default_server_port = 3074;

struct netadr_t {
  netadr_type type;
  uint8_t ip[4];
  uint16_t port; // network byte order (big-endian)
  uint16_t pad;
  int32_t local_net_id;
};
static_assert(offsetof(netadr_t, type) == 0x00);
static_assert(offsetof(netadr_t, ip) == 0x04);
static_assert(offsetof(netadr_t, port) == 0x08);
static_assert(sizeof(netadr_t) == 0x10);

struct command {
  command *next;
  const char *name;
  const char *auto_complete_dir;
  const char *auto_complete_ext;
  void (*function)();
  uint32_t console_access;
  uint32_t spare[3];
};
static_assert(offsetof(command, name) == 0x04);
static_assert(offsetof(command, function) == 0x10);

struct command_arguments {
  int nesting; // -1 when no command is running
  int local_client[8];
  int controller[8];
  int unknown[16];
  int count[8];
  const char **values[8];
};
static_assert(offsetof(command_arguments, count) == 0x84);
static_assert(offsetof(command_arguments, values) == 0xA4);

// BO1 dvarType_t values verified from Dvar_RegisterBool/Float/Int.
enum class setting_type : int { boolean = 0, decimal = 1, integer = 5, string = 7 };

union setting_value {
  bool boolean;
  int integer;
  float decimal;
  const char *string;
  uint8_t size[16];
};

struct setting {
  const char *name;
  const char *description;
  uint32_t hash;
  uint32_t flags;
  setting_type type;
  bool modified;
  setting_value current;
  setting_value latched;
  setting_value initial;
  setting_value saved;
  setting_value range;
  setting *hash_next;
  uint32_t padding;
};
static_assert(offsetof(setting, flags) == 0x0C);
static_assert(offsetof(setting, type) == 0x10);
static_assert(offsetof(setting, current) == 0x18);
static_assert(offsetof(setting, range) == 0x58);
static_assert(sizeof(setting) == 0x70);

// Engine parts found in the running game by cross-build patterns (never file hashes).
struct parts {
  setting *(*register_bool)(const char *name, bool value, uint32_t flags, const char *description);
  setting *(*register_int)(const char *name, int value, int min, int max, uint32_t flags, const char *description);
  setting *(*register_float)(const char *name, float value, float min, float max, uint32_t flags,
                             const char *description);
  setting **settings;
  const int *setting_count;

  void (*add_command)(const char *name, void (*function)(), command *record);
  void (*run_command)(int local_client, int controller, const char *text);
  void (*cbuf_add_text)(int local_client, const char *text);
  command **commands;

  void *(*thread_value)(int which); // 4: CmdArgs of the running command
  const uint32_t *tls_index;
  uint32_t thread_values_offset;
  uint32_t *main_thread_id;

  uintptr_t com_frame_call; // E8 call site inside WinMain's main loop
  void (*com_frame)();
  void (*sys_print)(const char *message);
  uintptr_t sys_print_conbuf_call; // E8 call to Conbuf_AppendText inside Sys_Print

  // Asset & GSC scripting engine functions (BO1 RawFile-based GSC)
  void *(*db_find_xasset_header)(int type, const char *name, bool allow_create_default, int wait_time);
  std::vector<uintptr_t> rawfile_asset_calls; // All E8 calls to DB_FindXAssetHeader(ASSET_TYPE_RAWFILE)
  unsigned int (*scr_load_script)(int inst, const char *filename);
  int (*scr_get_function_handle)(int inst, const char *filename, const char *funcname);
  uint16_t (*scr_exec_thread)(int inst, int handle, unsigned int param_count);
  void (*scr_free_thread)(uint16_t thread_id, int inst);
  uintptr_t scr_start_gametype_exec_call; // E8 call to Scr_ExecThread inside Scr_StartGameType (MP)

  // Networking & direct-connect engine functions
  void (*cl_connect_f)();
  int (*net_string_to_adr)(const char *text, netadr_t *out);
  bool (*net_out_of_band_print)(int sock, netadr_t adr, const char *data);
  uintptr_t cl_connectionless_packet;
  std::vector<uintptr_t> cl_oob_calls;
  void (*svc_connectionless_packet)(netadr_t from, void *msg);
  std::vector<uintptr_t> svc_oob_calls;

  // Dedicated server dvar pointer (MP)
  setting **com_dedicated;

  bool complete() const;
  bool gsc_complete() const;
  bool network_complete() const;
  bool dedicated_complete() const;
};

const parts &find();
const parts &rescan();
} // namespace engine
