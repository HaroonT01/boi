#include "bd_storage.hpp"

#include "../../component/steam.hpp"
#include "../../game.hpp"
#include "../../log.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>

namespace demonware {
namespace {
std::string sanitize_filename(const std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (const char c : raw) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.') {
      out.push_back(c);
    } else if (c == '/' || c == '\\') {
      out.push_back('_');
    }
  }
  while (!out.empty() && out.front() == '.') {
    out.erase(out.begin());
  }
  if (out.find("..") != std::string::npos) {
    return {};
  }
  return out;
}

std::filesystem::path user_dir(const uint64_t user_id) {
  const uint64_t uid = user_id ? user_id : steam::user_id();
  return storage_root() / "users" / std::to_string(uid);
}

std::filesystem::path publisher_dir() { return storage_root() / "publisher"; }

bool read_bytes(const std::filesystem::path &path, std::vector<uint8_t> &out) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    return false;
  }
  const std::streamoff size = in.tellg();
  if (size < 0 || size > 16 * 1024 * 1024) {
    return false;
  }
  out.resize(static_cast<size_t>(size));
  in.seekg(0, std::ios::beg);
  return size == 0 || static_cast<bool>(in.read(reinterpret_cast<char *>(out.data()), size));
}

bool write_bytes(const std::filesystem::path &path, const std::vector<uint8_t> &data) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  if (!data.empty()) {
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
  }
  return static_cast<bool>(out);
}
} // namespace

std::filesystem::path storage_root() {
  wchar_t env_dir[MAX_PATH]{};
  const DWORD env_len = GetEnvironmentVariableW(L"BO1_CLIENT_STORAGE_DIR", env_dir, MAX_PATH);
  if (env_len > 0 && env_len < MAX_PATH) {
    return std::filesystem::path(std::wstring(env_dir, env_len));
  }

  wchar_t exe[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (exe_len > 0 && exe_len < MAX_PATH) {
    const char *mode_dir = game::identify().which == game::mode::singleplayer ? "sp" : "mp";
    return std::filesystem::path(exe).parent_path() / "bo1-client" / "storage" / mode_dir;
  }
  return std::filesystem::path("bo1-client") / "storage";
}

bd_storage::bd_storage() : service(10, "bdStorage") {
  register_task(6, [this](service_server *s, byte_buffer *b) { list_publisher_files(s, b); });
  register_task(7, [this](service_server *s, byte_buffer *b) { get_publisher_file(s, b); });
  register_task(10, [this](service_server *s, byte_buffer *b) { set_user_file(s, b); });
  register_task(11, [this](service_server *s, byte_buffer *b) { set_user_file(s, b); });
  register_task(12, [this](service_server *s, byte_buffer *b) { get_user_file(s, b); });
  register_task(13, [this](service_server *s, byte_buffer *b) { delete_user_file(s, b); });
  register_task(14, [this](service_server *s, byte_buffer *b) { list_user_files(s, b); });
}

void bd_storage::list_publisher_files(service_server *server, byte_buffer * /*buffer*/) {
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  std::error_code ec;
  const auto dir = publisher_dir();
  if (std::filesystem::is_directory(dir, ec)) {
    for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
      if (!entry.is_regular_file(ec)) {
        continue;
      }
      byte_buffer info;
      info.write_uint32(static_cast<uint32_t>(entry.file_size(ec)));
      info.write_uint32(static_cast<uint32_t>(std::time(nullptr)));
      info.write_string(entry.path().filename().string());
      reply.add_result(info);
    }
  }
  server->send_reply(reply);
}

void bd_storage::get_publisher_file(service_server *server, byte_buffer *buffer) {
  std::string filename;
  buffer->read_string(filename);
  const std::string safe = sanitize_filename(filename);

  std::vector<uint8_t> data;
  if (!safe.empty() && read_bytes(publisher_dir() / safe, data)) {
    service_reply reply(1, server->next_transaction_id(), bd_no_error);
    byte_buffer result;
    result.write_blob(data);
    reply.add_result(result);
    server->send_reply(reply);
    logging::write("[dw/storage] served publisher file %s (%zu bytes)", safe.c_str(), data.size());
    return;
  }
  service_reply reply(1, server->next_transaction_id(), bd_no_file);
  server->send_reply(reply);
}

void bd_storage::set_user_file(service_server *server, byte_buffer *buffer) {
  std::string filename;
  std::vector<uint8_t> data;
  buffer->read_string(filename);
  // Some Demonware clients send a bool/uint32 flag before the blob; accept both layouts cleanly.
  if (!buffer->read_blob(data)) {
    bool priv = false;
    uint32_t flags = 0;
    if (buffer->read_bool(priv) || buffer->read_uint32(flags)) {
      buffer->read_blob(data);
    }
  }

  const std::string safe = sanitize_filename(filename);
  if (safe.empty() || !write_bytes(user_dir(0) / safe, data)) {
    service_reply reply(1, server->next_transaction_id(), bd_handle_task_failed);
    server->send_reply(reply);
    return;
  }

  logging::write("[dw/storage] saved user file %s (%zu bytes)", safe.c_str(), data.size());
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  server->send_reply(reply);
}

void bd_storage::get_user_file(service_server *server, byte_buffer *buffer) {
  std::string filename;
  buffer->read_string(filename);
  const std::string safe = sanitize_filename(filename);

  std::vector<uint8_t> data;
  if (!safe.empty() && read_bytes(user_dir(0) / safe, data)) {
    service_reply reply(1, server->next_transaction_id(), bd_no_error);
    byte_buffer result;
    result.write_blob(data);
    reply.add_result(result);
    server->send_reply(reply);
    logging::write("[dw/storage] loaded user file %s (%zu bytes)", safe.c_str(), data.size());
    return;
  }

  service_reply reply(1, server->next_transaction_id(), bd_no_file);
  server->send_reply(reply);
}

void bd_storage::delete_user_file(service_server *server, byte_buffer *buffer) {
  std::string filename;
  buffer->read_string(filename);
  const std::string safe = sanitize_filename(filename);
  if (!safe.empty()) {
    std::error_code ec;
    std::filesystem::remove(user_dir(0) / safe, ec);
  }
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  server->send_reply(reply);
}

void bd_storage::list_user_files(service_server *server, byte_buffer * /*buffer*/) {
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  std::error_code ec;
  const auto dir = user_dir(0);
  if (std::filesystem::is_directory(dir, ec)) {
    for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
      if (!entry.is_regular_file(ec)) {
        continue;
      }
      byte_buffer info;
      info.write_uint64(steam::user_id());
      info.write_string(entry.path().filename().string());
      info.write_uint32(static_cast<uint32_t>(entry.file_size(ec)));
      info.write_uint32(static_cast<uint32_t>(std::time(nullptr)));
      reply.add_result(info);
    }
  }
  server->send_reply(reply);
}

std::vector<std::string> bd_storage::list_local_files() {
  std::vector<std::string> files;
  std::error_code ec;
  const auto root = storage_root();
  if (!std::filesystem::is_directory(root, ec)) {
    return files;
  }
  for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (it->is_regular_file(ec)) {
      files.push_back(std::filesystem::relative(it->path(), root, ec).generic_string());
    }
  }
  std::sort(files.begin(), files.end());
  return files;
}
} // namespace demonware
