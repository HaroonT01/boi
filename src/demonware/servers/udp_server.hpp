#pragma once

#include "base_server.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace demonware {
struct udp_datagram {
  uint32_t remote_ip{};   // host byte order
  uint16_t remote_port{}; // host byte order
  std::vector<uint8_t> payload;
};

// Datagram UDP server (used by Demonware STUN NAT discovery).
class udp_server : public base_server {
public:
  using base_server::base_server;

  virtual void handle_datagram(uint32_t client_ip, uint16_t client_port, const uint8_t *data, size_t len) = 0;
  bool pop_datagram(udp_datagram &out);
  bool has_pending_output() const;
  void reset();

protected:
  void queue_datagram(uint32_t remote_ip, uint16_t remote_port, std::vector<uint8_t> payload);

private:
  mutable std::mutex mutex_;
  std::deque<udp_datagram> queue_;
};
} // namespace demonware
