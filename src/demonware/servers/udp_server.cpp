#include "udp_server.hpp"

namespace demonware {
void udp_server::queue_datagram(const uint32_t remote_ip, const uint16_t remote_port, std::vector<uint8_t> payload) {
  std::lock_guard lock(mutex_);
  queue_.push_back({remote_ip, remote_port, std::move(payload)});
}

bool udp_server::pop_datagram(udp_datagram &out) {
  std::lock_guard lock(mutex_);
  if (queue_.empty()) {
    return false;
  }
  out = std::move(queue_.front());
  queue_.pop_front();
  return true;
}

bool udp_server::has_pending_output() const {
  std::lock_guard lock(mutex_);
  return !queue_.empty();
}

void udp_server::reset() {
  std::lock_guard lock(mutex_);
  queue_.clear();
}
} // namespace demonware
