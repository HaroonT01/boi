#include "stun_server.hpp"

#include "../byte_buffer.hpp"

namespace demonware {
stun_server::stun_server(const uint32_t virtual_ip) : udp_server("stun.us.demonware.net", virtual_ip) {}

void stun_server::handle_datagram(const uint32_t client_ip, const uint16_t client_port, const uint8_t *data,
                                  const size_t len) {
  if (!data || len < 1) {
    return;
  }
  const uint8_t type = data[0];
  byte_buffer reply;
  reply.set_use_data_types(false);

  // Demonware STUN packet types:
  //   0x1E (30): IP/port discovery -> reply 0x1F (31) with version, padding, client IP & port
  //   0x14 (20): NAT check         -> reply 0x15 (21) with version, padding, client IP & port
  const uint8_t reply_type = (type == 0x1E) ? 0x1F : static_cast<uint8_t>(type + 1);
  reply.write_byte(reply_type);
  reply.write_byte(2); // protocol version
  reply.write_byte(0); // padding
  reply.write_byte(0);
  reply.write_uint32(client_ip ? client_ip : 0x0100007FU); // 127.0.0.1 fallback
  reply.write_uint16(client_port ? client_port : 3074U);
  reply.write_uint16(0);

  queue_datagram(virtual_ip(), 3074, reply.bytes());
  packets_handled_.fetch_add(1, std::memory_order_relaxed);
}
} // namespace demonware
