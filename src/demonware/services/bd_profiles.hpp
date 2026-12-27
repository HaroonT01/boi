#pragma once

#include "../service.hpp"

namespace demonware {
// Service 8 (0x08): local player public & private profile storage.
class bd_profiles final : public service {
public:
  bd_profiles();

private:
  void get_public_infos(service_server *server, byte_buffer *buffer);
  void set_public_info(service_server *server, byte_buffer *buffer);
  void get_private_info(service_server *server, byte_buffer *buffer);
  void set_private_info(service_server *server, byte_buffer *buffer);
  void delete_profile(service_server *server, byte_buffer *buffer);
};
} // namespace demonware
