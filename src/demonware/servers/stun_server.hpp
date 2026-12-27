#pragma once

#include "udp_server.hpp"

#include <atomic>
#include <cstdint>

namespace demonware {
// Emulates *stun*.demonware.net:3074 (NAT/external-IP discovery).
class stun_server final : public udp_server {
public:
  explicit stun_server(uint32_t virtual_ip);

  void handle_datagram(uint32_t client_ip, uint16_t client_port, const uint8_t *data, size_t len) override;
  uint32_t packets_handled() const { return packets_handled_.load(std::memory_order_acquire); }

private:
  std::atomic<uint32_t> packets_handled_{0};
};
} // namespace demonware
