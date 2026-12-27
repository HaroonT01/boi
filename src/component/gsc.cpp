#include "gsc.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"
#include "command.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gsc {
namespace {
struct cached_rawfile {
  std::string name;
  std::vector<uint8_t> bytes;
  engine::raw_file asset{};
};

std::mutex cache_mutex;
std::unordered_map<std::string, std::unique_ptr<cached_rawfile>> asset_cache;

void *(*original_db_find_xasset_header)(int type, const char *name, bool allow_create_default, int wait_time) = nullptr;
uint16_t (*original_scr_exec_thread)(int inst, int handle, unsigned int param_count) = nullptr;

std::string normalize_path(const std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (const char c : input) {
    const char norm = (c == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (norm == '/' && (out.empty() || out.back() == '/')) {
      continue;
    }
    out.push_back(norm);
  }
  return out;
}

bool is_safe_relative(const std::string_view norm) {
  if (norm.empty() || norm.front() == '/' || norm.find(':') != std::string_view::npos) {
    return false;
  }
  size_t pos = 0;
  while (pos < norm.size()) {
    const size_t slash = norm.find('/', pos);
    const std::string_view seg = (slash == std::string_view::npos) ? norm.substr(pos) : norm.substr(pos, slash - pos);
    if (seg == ".." || seg == ".") {
      return false;
    }
    if (slash == std::string_view::npos) {
      break;
    }
    pos = slash + 1;
  }
  return true;
}

bool ends_with(const std::string_view s, const std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

bool is_gsc_or_csc(const std::string_view norm) { return ends_with(norm, ".gsc") || ends_with(norm, ".csc"); }

bool is_override_path(const std::string_view norm) {
  return norm.rfind("maps/", 0) == 0 || norm.rfind("clientscripts/", 0) == 0 || norm.rfind("common_scripts/", 0) == 0 ||
         norm.rfind("animscripts/", 0) == 0 || norm.rfind("codescripts/", 0) == 0;
}

bool read_file_text(const std::filesystem::path &path, std::string &out) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    return false;
  }
  const std::streamoff size = in.tellg();
  if (size <= 0 || size > 4 * 1024 * 1024) {
    return false;
  }
  out.resize(static_cast<size_t>(size));
  in.seekg(0, std::ios::beg);
  if (!in.read(out.data(), size)) {
    return false;
  }
  // Reject binary/null-containing files as plaintext BO1 GSC sources.
  return out.find('\0') == std::string::npos;
}

uint32_t adler32(const uint8_t *data, const size_t len) {
  constexpr uint32_t mod = 65521U;
  uint32_t s1 = 1;
  uint32_t s2 = 0;
  for (size_t i = 0; i < len; ++i) {
    s1 = (s1 + data[i]) % mod;
    s2 = (s2 + s1) % mod;
  }
  return (s2 << 16) | s1;
}

void *db_find_rawfile_stub(const int type, const char *name, const bool allow_create_default, const int wait_time) {
  if (type == engine::asset_type_rawfile && name && *name) {
    if (engine::raw_file *custom = resolve_rawfile(name)) {
      return custom;
    }
  }
  return original_db_find_xasset_header ? original_db_find_xasset_header(type, name, allow_create_default, wait_time)
                                        : nullptr;
}

void load_standalone_scripts() {
  const engine::parts &parts = engine::find();
  if (!parts.scr_load_script || !parts.scr_get_function_handle || !parts.scr_exec_thread || !parts.scr_free_thread) {
    return;
  }
  const auto scripts = discover_scripts();
  int loaded = 0;
  for (const auto &s : scripts) {
    if (s.is_override || !s.valid_source || !ends_with(s.asset_name, ".gsc")) {
      continue;
    }
    if (!parts.scr_load_script(0, s.load_name.c_str())) {
      logging::write("[gsc] failed to load standalone script %s", s.asset_name.c_str());
      continue;
    }
    int handle = parts.scr_get_function_handle(0, s.load_name.c_str(), "init");
    if (!handle) {
      handle = parts.scr_get_function_handle(0, s.load_name.c_str(), "main");
    }
    if (handle) {
      const uint16_t tid = parts.scr_exec_thread(0, handle, 0);
      parts.scr_free_thread(tid, 0);
      logging::write("[gsc] executed %s", s.asset_name.c_str());
      ++loaded;
    }
  }
  if (loaded > 0) {
    logging::write("[gsc] started %d custom script(s)", loaded);
  }
}

uint16_t scr_start_gametype_exec_stub(const int inst, const int handle, const unsigned int param_count) {
  const uint16_t result = original_scr_exec_thread ? original_scr_exec_thread(inst, handle, param_count) : 0;
  if (inst == 0) {
    load_standalone_scripts();
  }
  return result;
}

bool text_patches_disabled() { return GetEnvironmentVariableW(L"BO1_CLIENT_NO_TEXT_PATCH", nullptr, 0) != 0; }

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    const engine::parts &parts = engine::find();
    if (!parts.gsc_complete() || text_patches_disabled()) {
      return;
    }

    original_db_find_xasset_header = parts.db_find_xasset_header;
    int hooked_lookups = 0;
    for (const uintptr_t site : parts.rawfile_asset_calls) {
      if (hook::call(site, reinterpret_cast<void *>(db_find_rawfile_stub))) {
        ++hooked_lookups;
      }
    }

    bool hooked_start = false;
    if (parts.scr_start_gametype_exec_call) {
      uintptr_t orig_exec = 0;
      if (hook::call(parts.scr_start_gametype_exec_call, reinterpret_cast<void *>(scr_start_gametype_exec_stub),
                     &orig_exec)) {
        original_scr_exec_thread =
            reinterpret_cast<uint16_t (*)(int, int, unsigned int)>(orig_exec);
        hooked_start = true;
      }
    }

    logging::write("[gsc] hooked %d/%zu RawFile lookups, Scr_StartGameType=%s", hooked_lookups,
                   parts.rawfile_asset_calls.size(), hooked_start ? "ok" : "n/a");

    command::add("gsc_list", [] {
      const auto root = scripts_root();
      const auto list = discover_scripts();
      logging::write("[gsc] scripts folder: %s (%zu file(s))", root.string().c_str(), list.size());
      for (const auto &s : list) {
        logging::write("[gsc]   %s [%s, %s]", s.asset_name.c_str(), s.is_override ? "override" : "standalone",
                       s.valid_source ? "valid" : "invalid");
      }
    });

    command::add("gsc_clear_cache", [] {
      clear_cache();
      logging::write("[gsc] cleared custom RawFile cache");
    });
  }

  void pre_destroy() override { clear_cache(); }
};
} // namespace

std::filesystem::path scripts_root() {
  wchar_t env_dir[MAX_PATH]{};
  const DWORD env_len = GetEnvironmentVariableW(L"BO1_CLIENT_SCRIPTS_DIR", env_dir, MAX_PATH);
  if (env_len > 0 && env_len < MAX_PATH) {
    return std::filesystem::path(std::wstring(env_dir, env_len));
  }
  wchar_t exe[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (exe_len > 0 && exe_len < MAX_PATH) {
    const char *mode_dir = game::identify().which == game::mode::singleplayer ? "sp" : "mp";
    return std::filesystem::path(exe).parent_path() / "bo1-client" / "scripts" / mode_dir;
  }
  return std::filesystem::path("bo1-client") / "scripts";
}

std::vector<discovered_script> discover_scripts() {
  std::vector<discovered_script> result;
  const auto root = scripts_root();
  std::error_code ec;
  if (!std::filesystem::is_directory(root, ec)) {
    return result;
  }
  for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec)) {
      continue;
    }
    const auto rel = std::filesystem::relative(it->path(), root, ec);
    if (ec) {
      continue;
    }
    const std::string norm = normalize_path(rel.generic_string());
    if (!is_safe_relative(norm) || !is_gsc_or_csc(norm)) {
      continue;
    }
    std::string text;
    const bool ok = read_file_text(it->path(), text);
    discovered_script entry;
    entry.asset_name = norm;
    entry.load_name = norm.substr(0, norm.size() - 4);
    entry.file_path = it->path();
    entry.is_override = is_override_path(norm);
    entry.valid_source = ok;
    result.push_back(std::move(entry));
  }
  std::sort(result.begin(), result.end(),
            [](const discovered_script &a, const discovered_script &b) { return a.asset_name < b.asset_name; });
  return result;
}

std::vector<uint8_t> pack_rawfile_zlib(const std::string_view source) {
  std::vector<uint8_t> zstream;
  zstream.push_back(0x78); // CMF: deflate, 32K window
  zstream.push_back(0x01); // FLG: no dict, check bits valid

  const auto *src = reinterpret_cast<const uint8_t *>(source.data());
  const size_t total = source.size();
  size_t offset = 0;
  do {
    const size_t chunk = std::min<size_t>(65535, total - offset);
    const bool final_block = (offset + chunk == total);
    zstream.push_back(final_block ? 0x01 : 0x00);
    const uint16_t len16 = static_cast<uint16_t>(chunk);
    const uint16_t nlen16 = static_cast<uint16_t>(~len16);
    zstream.push_back(static_cast<uint8_t>(len16 & 0xFF));
    zstream.push_back(static_cast<uint8_t>((len16 >> 8) & 0xFF));
    zstream.push_back(static_cast<uint8_t>(nlen16 & 0xFF));
    zstream.push_back(static_cast<uint8_t>((nlen16 >> 8) & 0xFF));
    if (chunk > 0) {
      zstream.insert(zstream.end(), src + offset, src + offset + chunk);
    }
    offset += chunk;
  } while (offset < total);

  const uint32_t checksum = adler32(src, total);
  zstream.push_back(static_cast<uint8_t>((checksum >> 24) & 0xFF));
  zstream.push_back(static_cast<uint8_t>((checksum >> 16) & 0xFF));
  zstream.push_back(static_cast<uint8_t>((checksum >> 8) & 0xFF));
  zstream.push_back(static_cast<uint8_t>(checksum & 0xFF));

  std::vector<uint8_t> out(8 + zstream.size());
  const uint32_t uncomp_len = static_cast<uint32_t>(total);
  const uint32_t comp_len = static_cast<uint32_t>(zstream.size());
  std::memcpy(out.data(), &uncomp_len, 4);
  std::memcpy(out.data() + 4, &comp_len, 4);
  std::memcpy(out.data() + 8, zstream.data(), zstream.size());
  return out;
}

bool unpack_rawfile_zlib(const uint8_t *data, const size_t len, std::string &out) {
  out.clear();
  if (!data || len < 14) {
    return false;
  }
  uint32_t uncomp_len = 0, comp_len = 0;
  std::memcpy(&uncomp_len, data, 4);
  std::memcpy(&comp_len, data + 4, 4);
  if (8 + comp_len > len || comp_len < 6) {
    return false;
  }
  const uint8_t *z = data + 8;
  if (z[0] != 0x78 || ((static_cast<uint16_t>(z[0]) * 256U + z[1]) % 31U) != 0) {
    return false;
  }
  size_t pos = 2;
  const size_t body_end = comp_len - 4;
  bool final_block = false;
  while (!final_block) {
    if (pos + 5 > body_end) {
      return false;
    }
    const uint8_t hdr = z[pos++];
    final_block = (hdr & 1) != 0;
    if ((hdr & 6) != 0) {
      return false; // stored blocks only
    }
    const uint16_t blen = static_cast<uint16_t>(z[pos] | (z[pos + 1] << 8));
    const uint16_t nlen = static_cast<uint16_t>(z[pos + 2] | (z[pos + 3] << 8));
    pos += 4;
    if (static_cast<uint16_t>(blen ^ nlen) != 0xFFFF || pos + blen > body_end) {
      return false;
    }
    out.append(reinterpret_cast<const char *>(z + pos), blen);
    pos += blen;
  }
  if (pos != body_end || out.size() != uncomp_len) {
    return false;
  }
  const uint32_t expected = (static_cast<uint32_t>(z[body_end]) << 24) |
                            (static_cast<uint32_t>(z[body_end + 1]) << 16) |
                            (static_cast<uint32_t>(z[body_end + 2]) << 8) |
                            static_cast<uint32_t>(z[body_end + 3]);
  return adler32(reinterpret_cast<const uint8_t *>(out.data()), out.size()) == expected;
}

engine::raw_file *resolve_rawfile(const std::string_view name) {
  std::string norm = normalize_path(name);
  if (!is_safe_relative(norm) || !is_gsc_or_csc(norm)) {
    return nullptr;
  }

  std::lock_guard lock(cache_mutex);
  if (const auto it = asset_cache.find(norm); it != asset_cache.end()) {
    return &it->second->asset;
  }

  const auto file_path = scripts_root() / std::filesystem::path(norm);
  std::error_code ec;
  if (!std::filesystem::is_regular_file(file_path, ec)) {
    return nullptr;
  }

  std::string text;
  if (!read_file_text(file_path, text)) {
    logging::write("[gsc] ignoring %s: invalid or binary script file", norm.c_str());
    return nullptr;
  }

  auto entry = std::make_unique<cached_rawfile>();
  entry->name = norm;
  entry->bytes = pack_rawfile_zlib(text);
  entry->asset.name = entry->name.c_str();
  entry->asset.len = static_cast<int>(entry->bytes.size());
  entry->asset.buffer = reinterpret_cast<const char *>(entry->bytes.data());

  engine::raw_file *ptr = &entry->asset;
  asset_cache.emplace(norm, std::move(entry));
  logging::write("[gsc] loaded custom RawFile %s (%zu source bytes)", norm.c_str(), text.size());
  return ptr;
}

void clear_cache() {
  std::lock_guard lock(cache_mutex);
  asset_cache.clear();
}

REGISTER_COMPONENT(component)
} // namespace gsc
