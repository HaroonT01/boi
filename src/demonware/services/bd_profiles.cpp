#include "bd_profiles.hpp"

#include "../../component/steam.hpp"
#include "../../log.hpp"
#include "bd_storage.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

namespace demonware {
namespace {
std::filesystem::path profile_path(const uint64_t uid, const char *kind) {
  const uint64_t id = uid ? uid : steam::user_id();
  return storage_root() / "profiles" / (std::to_string(id) + "_" + kind + ".bin");
}

bool load_blob(const std::filesystem::path &path, std::vector<uint8_t> &out) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    return false;
  }
  const std::streamoff size = in.tellg();
  if (size < 0 || size > 1024 * 1024) {
    return false;
  }
  out.resize(static_cast<size_t>(size));
  in.seekg(0, std::ios::beg);
  return size == 0 || static_cast<bool>(in.read(reinterpret_cast<char *>(out.data()), size));
}

bool save_blob(const std::filesystem::path &path, const std::vector<uint8_t> &data) {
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

bd_profiles::bd_profiles() : service(8, "bdProfiles") {
  register_task(1, [this](service_server *s, byte_buffer *b) { get_public_infos(s, b); });
  register_task(2, [this](service_server *s, byte_buffer *b) { set_public_info(s, b); });
  register_task(3, [this](service_server *s, byte_buffer *b) { get_private_info(s, b); });
  register_task(4, [this](service_server *s, byte_buffer *b) { set_private_info(s, b); });
  register_task(5, [this](service_server *s, byte_buffer *b) { delete_profile(s, b); });
}

void bd_profiles::get_public_infos(service_server *server, byte_buffer *buffer) {
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  uint64_t uid = 0;
  while (buffer->read_uint64(uid)) {
    std::vector<uint8_t> data;
    load_blob(profile_path(uid, "public"), data);
    byte_buffer entry;
    entry.write_uint64(uid);
    entry.write_int32(0); // intProfileParam
    entry.write_blob(data);
    reply.add_result(entry);
  }
  server->send_reply(reply);
}

void bd_profiles::set_public_info(service_server *server, byte_buffer *buffer) {
  int32_t int_param = 0;
  std::vector<uint8_t> data;
  buffer->read_int32(int_param);
  buffer->read_blob(data);
  save_blob(profile_path(steam::user_id(), "public"), data);
  logging::write("[dw/profiles] saved public profile (%zu bytes)", data.size());
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  server->send_reply(reply);
}

void bd_profiles::get_private_info(service_server *server, byte_buffer * /*buffer*/) {
  std::vector<uint8_t> data;
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  if (load_blob(profile_path(steam::user_id(), "private"), data)) {
    byte_buffer entry;
    entry.write_blob(data);
    reply.add_result(entry);
  }
  server->send_reply(reply);
}

void bd_profiles::set_private_info(service_server *server, byte_buffer *buffer) {
  std::vector<uint8_t> data;
  buffer->read_blob(data);
  save_blob(profile_path(steam::user_id(), "private"), data);
  logging::write("[dw/profiles] saved private profile (%zu bytes)", data.size());
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  server->send_reply(reply);
}

void bd_profiles::delete_profile(service_server *server, byte_buffer * /*buffer*/) {
  std::error_code ec;
  std::filesystem::remove(profile_path(steam::user_id(), "public"), ec);
  std::filesystem::remove(profile_path(steam::user_id(), "private"), ec);
  service_reply reply(1, server->next_transaction_id(), bd_no_error);
  server->send_reply(reply);
}
} // namespace demonware
