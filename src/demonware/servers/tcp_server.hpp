#pragma once

#include "base_server.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace demonware {
// Framed TCP server (handles Demonware length-prefixed frames: [uint32 len][payload]).
class tcp_server : public base_server {
public:
  using base_server::base_server;

  void handle_input(const uint8_t *data, size_t len);
  size_t read_output(uint8_t *out, size_t max_len);
  bool has_pending_output() const;
  void reset();

protected:
  virtual void handle_frame(const uint8_t *data, size_t len) = 0;
  void queue_output(const std::vector<uint8_t> &bytes);

private:
  mutable std::mutex mutex_;
  std::vector<uint8_t> recv_buf_;
  std::deque<uint8_t> send_queue_;
};
} // namespace demonware
