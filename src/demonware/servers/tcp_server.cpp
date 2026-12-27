#include "tcp_server.hpp"

#include <algorithm>
#include <cstring>

namespace demonware {
void tcp_server::handle_input(const uint8_t *data, const size_t len) {
  if (!data || len == 0) {
    return;
  }
  std::vector<std::vector<uint8_t>> frames;
  {
    std::lock_guard lock(mutex_);
    recv_buf_.insert(recv_buf_.end(), data, data + len);

    while (recv_buf_.size() >= 4) {
      uint32_t frame_size = 0;
      std::memcpy(&frame_size, recv_buf_.data(), sizeof(frame_size));
      if (frame_size == 0 || frame_size > 1024 * 1024) {
        recv_buf_.clear();
        break;
      }
      if (recv_buf_.size() < 4 + frame_size) {
        break;
      }
      frames.emplace_back(recv_buf_.begin() + 4, recv_buf_.begin() + 4 + static_cast<std::ptrdiff_t>(frame_size));
      recv_buf_.erase(recv_buf_.begin(), recv_buf_.begin() + 4 + static_cast<std::ptrdiff_t>(frame_size));
    }
  }

  for (const auto &frame : frames) {
    handle_frame(frame.data(), frame.size());
  }
}

void tcp_server::queue_output(const std::vector<uint8_t> &bytes) {
  if (bytes.empty()) {
    return;
  }
  std::lock_guard lock(mutex_);
  send_queue_.insert(send_queue_.end(), bytes.begin(), bytes.end());
}

size_t tcp_server::read_output(uint8_t *out, const size_t max_len) {
  if (!out || max_len == 0) {
    return 0;
  }
  std::lock_guard lock(mutex_);
  const size_t count = std::min(max_len, send_queue_.size());
  for (size_t i = 0; i < count; ++i) {
    out[i] = send_queue_.front();
    send_queue_.pop_front();
  }
  return count;
}

bool tcp_server::has_pending_output() const {
  std::lock_guard lock(mutex_);
  return !send_queue_.empty();
}

void tcp_server::reset() {
  std::lock_guard lock(mutex_);
  recv_buf_.clear();
  send_queue_.clear();
}
} // namespace demonware
