#pragma once

#include "../service.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace demonware {
// Shared local persistence root (<game>/bo2-client/storage/<mp|zm> or BO2_CLIENT_STORAGE_DIR).
std::filesystem::path storage_root();

// Service 10 (0x0A): local disk storage for user profiles/stats/unlocks and publisher files.
class bd_storage final : public service {
public:
  bd_storage();

  static std::vector<std::string> list_local_files();

private:
  void list_publisher_files(service_server *server, byte_buffer *buffer);
  void get_publisher_file(service_server *server, byte_buffer *buffer);
  void set_user_file(service_server *server, byte_buffer *buffer);
  void get_user_file(service_server *server, byte_buffer *buffer);
  void delete_user_file(service_server *server, byte_buffer *buffer);
  void list_user_files(service_server *server, byte_buffer *buffer);
};
} // namespace demonware
